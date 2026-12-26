// MGPU Bridge - adapter enumeration and selection (T2).
//
// The renderer is the game's real D3D device, identified by its LUID. That is
// the only source that may authorise a choice; the first init_device event is
// provisional because UE5 probes adapters before creating the real device.
//
// The choice itself has only two facts:
//   - the game's adapter must be a real device: not software and positively
//     located on the PCI bus by the kernel (D3DKMT_ADAPTERADDRESS);
//   - the NR card is the only other real NVIDIA adapter.
// "NR card" is a role, not a display/cable role. Output counts, display
// ownership, names, SubSystem ids and video memory are diagnostics only.
//
// Unknown is not physical. A failed kernel query refuses instead of falling
// through to a guess. A virtual display clone can copy every DXGI identity
// (including SubSysId), but in the measured drivers its BDF is the all-ones
// sentinel because it sits on ROOT\DISPLAY rather than PCI.
//
// Manual choice is an opt-in launcher-facing request in mgpu.selection.ini:
// absent or Override=0 is the automatic path above. The request narrows the
// same physical/NVIDIA set by BDF; it never bypasses identity checks, and a
// miss or duplicate refuses without falling back to automatic.
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <reshade.hpp>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <vector>

#include "adapter.hpp"
#include "adapter_selection.hpp"
#include "diag.hpp"
#include "mgpu_ini_parser.hpp"   // the same comment/BOM-aware key reader for the launcher sidecar

namespace mgpu::adapter
{
namespace
{
    struct entry
    {
        IDXGIAdapter1 *adapter = nullptr;
        LUID luid{};
        UINT flags = 0;
        UINT vendor_id = 0;
        UINT device_id = 0;
        UINT subsys_id = 0;
        UINT revision = 0;
        UINT64 dedicated_vram = 0;
        UINT outputs = 0;
        bool has_vmem_info = false;
        UINT64 vram_budget = 0;
        UINT64 vram_current_usage = 0;
        UINT64 vram_avail_reservation = 0;
        UINT64 vram_cur_reservation = 0;
        char desc[128]{};
    };

    struct state
    {
        std::atomic<bool> initialised{false};
        HANDLE ready = nullptr;
        std::mutex cs;
        std::vector<entry> table;
        bool table_enumerated = false;
        bool provisional_known = false;
        LUID provisional_luid{};
        bool decided = false;
        selection_result result;
        std::atomic<unsigned long long> last_sc_ms{0};
        std::atomic<unsigned long long> last_game_sc_ms{0};
        IDXGIAdapter3 *game_ad3 = nullptr;
        std::atomic<unsigned> game_sc_events{0};
        std::atomic<unsigned> non_d3d12_sc{0};
    };

    // ---- launcher-facing sidecar: mgpu.selection.ini (opt-in) ----
    bool g_override_oversized = false;

    const char *override_text(size_t *out_len)
    {
        static char buf[4097];   // 4096 bytes of content plus the terminator
        static size_t len = 0;
        static std::once_flag once;
        std::call_once(once, [] {
            wchar_t path[MAX_PATH * 2] = {};
            HMODULE h = nullptr;
            static const int anchor = 0;
            if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                    GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                    reinterpret_cast<LPCWSTR>(&anchor), &h) || h == nullptr)
                return;
            const DWORD got = GetModuleFileNameW(h, path, MAX_PATH * 2);
            if (got == 0 || got >= MAX_PATH * 2) return;
            wchar_t *sl = wcsrchr(path, L'\\');
            if (sl == nullptr) return;
            sl[1] = L'\0';
            wcscat_s(path, L"mgpu.selection.ini");
            FILE *f = nullptr;
            if (_wfopen_s(&f, path, L"rb") != 0 || f == nullptr) return;
            const size_t r = fread(buf, 1, sizeof buf - 1, f);
            const bool too_large = r == sizeof buf - 1 && fgetc(f) != EOF;
            fclose(f);
            if (too_large) { g_override_oversized = true; buf[0] = '\0'; return; }
            buf[r] = '\0';
            len = r;
        });
        if (len == 0) return nullptr;
        if (out_len != nullptr) *out_len = len;
        return buf;
    }

    struct override_keys
    {
        selection_override spec;
        bool file_present = false;
        bool malformed = false;
        bool ignored_disabled_keys = false;
        char why[240] = {};
    };

    bool copy_key_value(const char *text, size_t len, const char *key, char *dst, size_t cap)
    {
        const char *v = mgpu::config::find(text, len, key);
        if (v == nullptr || cap == 0) return false;
        while (*v == ' ' || *v == '\t') ++v;
        size_t i = 0;
        while (v[i] != '\0' && v[i] != '\r' && v[i] != '\n' && i + 1 < cap)
        {
            dst[i] = v[i];
            ++i;
        }
        while (i > 0 && (dst[i - 1] == ' ' || dst[i - 1] == '\t')) --i;
        dst[i] = '\0';
        return i > 0;
    }

    bool parse_bus_address(const char *txt, pci_address &out)
    {
        if (txt == nullptr || *txt == '\0') return false;
        unsigned value[3] = {};
        const char *p = txt;
        for (int part = 0; part < 3; ++part)
        {
            if (*p < '0' || *p > '9') return false;
            unsigned v = 0;
            int digits = 0;
            while (*p >= '0' && *p <= '9')
            {
                v = v * 10u + static_cast<unsigned>(*p - '0');
                if (++digits > 3 || v > 255u) return false;
                ++p;
            }
            value[part] = v;
            if (part != 2)
            {
                if (*p != ':') return false;
                ++p;
            }
        }
        if (*p != '\0' || value[1] > 31u || value[2] > 7u) return false;
        out.bus = value[0];
        out.device = value[1];
        out.function = value[2];
        return true;
    }

    override_keys read_override_keys()
    {
        override_keys k;
        size_t len = 0;
        const char *text = override_text(&len);
        if (text == nullptr)
        {
            if (g_override_oversized)
            {
                k.file_present = true;
                k.malformed = true;
                snprintf(k.why, sizeof k.why,
                         "mgpu.selection.ini exceeds 4096 bytes; refusing instead of treating it as absent");
            }
            return k;
        }
        k.file_present = true;

        char enabled[16] = {}, nr_txt[64] = {}, render_txt[64] = {};
        const bool has_enabled = copy_key_value(text, len, "Override", enabled, sizeof enabled);
        const bool has_nr = copy_key_value(text, len, "NRBus", nr_txt, sizeof nr_txt);
        const bool has_render = copy_key_value(text, len, "RenderBus", render_txt, sizeof render_txt);
        if (!has_enabled)
        {
            if (has_nr || has_render)
            {
                k.malformed = true;
                snprintf(k.why, sizeof k.why,
                         "mgpu.selection.ini has RenderBus/NRBus but no Override=; add Override=1 or remove the bus keys");
            }
            return k;
        }
        if (std::strcmp(enabled, "0") == 0)
        {
            k.ignored_disabled_keys = has_nr || has_render;
            return k;
        }
        if (std::strcmp(enabled, "1") != 0)
        {
            k.malformed = true;
            snprintf(k.why, sizeof k.why, "Override=\"%s\" is neither 0 nor 1", enabled);
            return k;
        }

        k.spec.enabled = true;
        if (!has_nr)
        {
            k.malformed = true;
            snprintf(k.why, sizeof k.why,
                     "Override=1 requires NRBus=bus:device:function (for example NRBus=2:0:0)");
            return k;
        }
        if (!parse_bus_address(nr_txt, k.spec.nr))
        {
            k.malformed = true;
            snprintf(k.why, sizeof k.why,
                     "NRBus=\"%s\" is not decimal bus:device:function (for example 2:0:0)", nr_txt);
            return k;
        }
        k.spec.has_nr = true;

        if (has_render)
        {
            if (!parse_bus_address(render_txt, k.spec.render))
            {
                k.malformed = true;
                snprintf(k.why, sizeof k.why,
                         "RenderBus=\"%s\" is not decimal bus:device:function (for example 1:0:0)", render_txt);
                return k;
            }
            k.spec.has_render = true;
        }
        return k;
    }

    // ---- kernel PCI location: the fact a display-only clone cannot copy ----
    struct kmt_open_luid { LUID AdapterLuid; UINT hAdapter; };
    struct kmt_close_adapter { UINT hAdapter; };
    struct kmt_query { UINT hAdapter; UINT type; void *data; UINT bytes; };
    struct kmt_address { UINT bus; UINT device; UINT function; };
    typedef LONG (WINAPI *pfn_kmt_open_luid)(kmt_open_luid *);
    typedef LONG (WINAPI *pfn_kmt_close_adapter)(const kmt_close_adapter *);
    typedef LONG (WINAPI *pfn_kmt_query)(const kmt_query *);

    struct kmt_api
    {
        pfn_kmt_open_luid open = nullptr;
        pfn_kmt_close_adapter close = nullptr;
        pfn_kmt_query query = nullptr;
    };

    const kmt_api &kmt()
    {
        static const kmt_api api = [] {
            kmt_api a{};
            HMODULE g = GetModuleHandleW(L"gdi32.dll");
            if (g != nullptr)
            {
                a.open = reinterpret_cast<pfn_kmt_open_luid>(
                    reinterpret_cast<void *>(GetProcAddress(g, "D3DKMTOpenAdapterFromLuid")));
                a.close = reinterpret_cast<pfn_kmt_close_adapter>(
                    reinterpret_cast<void *>(GetProcAddress(g, "D3DKMTCloseAdapter")));
                a.query = reinterpret_cast<pfn_kmt_query>(
                    reinterpret_cast<void *>(GetProcAddress(g, "D3DKMTQueryAdapterInfo")));
            }
            return a;
        }();
        return api;
    }

    pci_proof query_bus_address(LUID luid, pci_address &address)
    {
        const kmt_api &a = kmt();
        if (a.open == nullptr || a.close == nullptr || a.query == nullptr)
            return pci_proof::unknown;
        kmt_open_luid o{};
        o.AdapterLuid = luid;
        if (a.open(&o) != 0)
            return pci_proof::unknown;
        kmt_address addr{};
        kmt_query q{};
        q.hAdapter = o.hAdapter;
        q.type = 6u;   // KMTQAITYPE_ADAPTERADDRESS
        q.data = &addr;
        q.bytes = static_cast<UINT>(sizeof addr);
        const LONG qs = a.query(&q);
        kmt_close_adapter c{};
        c.hAdapter = o.hAdapter;
        a.close(&c);
        if (qs != 0)
            return pci_proof::unknown;
        if (addr.bus == 0xFFFFFFFFu && addr.device == 0xFFFFu && addr.function == 0xFFFFu)
            return pci_proof::absent;
        address.bus = addr.bus;
        address.device = addr.device;
        address.function = addr.function;
        return pci_proof::verified;
    }

    // [SELECT-ALIAS 2026-12-24] A display-attached adapter can appear twice:
    // once as a physical row with KMTQAITYPE_ADAPTERADDRESS, and once as a
    // display-only alias whose ADAPTERADDRESS is the all-ones sentinel.  The
    // D3D11/D3D12 device (and a SpecificAdapter pin) may get the alias LUID.
    // Windows' render-specific query names the physical render adapter behind
    // that alias.  Use it only to resolve the GAME's render identity; an alias
    // row is never admitted to the NR candidate set (the regular physical
    // proof above still decides that), and outputs/names/SubSys do not enter
    // the choice.  This also covers a physical non-NVIDIA renderer (A main,
    // N secondary) because it is a kernel PCI fact, not a vendor rule.
    pci_proof query_render_bus_address(LUID luid, pci_address &address)
    {
        const kmt_api &a = kmt();
        if (a.open == nullptr || a.close == nullptr || a.query == nullptr)
            return pci_proof::unknown;
        kmt_open_luid o{};
        o.AdapterLuid = luid;
        if (a.open(&o) != 0)
            return pci_proof::unknown;
        kmt_address addr{};
        kmt_query q{};
        q.hAdapter = o.hAdapter;
        q.type = 53u;   // KMTQAITYPE_ADAPTERADDRESS_RENDER
        q.data = &addr;
        q.bytes = static_cast<UINT>(sizeof addr);
        const LONG qs = a.query(&q);
        kmt_close_adapter c{};
        c.hAdapter = o.hAdapter;
        a.close(&c);
        if (qs != 0)
            return pci_proof::unknown;
        if (addr.bus == 0xFFFFFFFFu && addr.device == 0xFFFFu && addr.function == 0xFFFFu)
            return pci_proof::absent;
        address.bus = addr.bus;
        address.device = addr.device;
        address.function = addr.function;
        return pci_proof::verified;
    }

    state &st()
    {
        static state s;
        return s;
    }

    std::once_flag g_init_once;

    void ensure_init()
    {
        std::call_once(g_init_once, [] {
            st().ready = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            st().initialised.store(true, std::memory_order_release);
        });
    }

    bool luid_eq(const LUID &a, const LUID &b)
    {
        return a.LowPart == b.LowPart && a.HighPart == b.HighPart;
    }

    const char *decision_name(decision d)
    {
        switch (d)
        {
        case decision::automatic: return "automatic";
        case decision::manual:    return "manual";
        case decision::none:
        default:                                 return "none";
        }
    }

    const char *proof_name(pci_proof p)
    {
        switch (p)
        {
        case pci_proof::verified: return "verified";
        case pci_proof::absent:   return "absent";
        case pci_proof::unknown:
        default:                  return "unknown";
        }
    }

    void format_bus(const pci_address &a, char *out, size_t cap)
    {
        snprintf(out, cap, "%u:%u:%u", a.bus, a.device, a.function);
    }

    const char *refusal_name(refusal why)
    {
        switch (why)
        {
        case refusal::none:                  return "none";
        case refusal::bad_input:             return "bad-input";
        case refusal::game_luid_missing:     return "game-luid-missing";
        case refusal::game_luid_not_unique:  return "game-luid-not-unique";
        case refusal::render_not_physical:   return "render-not-physical";
        case refusal::request_missing_nr:    return "request-missing-nr";
        case refusal::render_mismatch:       return "render-mismatch";
        case refusal::nr_missing:            return "no-other-physical-nvidia";
        case refusal::nr_ambiguous:          return "multiple-physical-nvidia";
        case refusal::nr_request_missing:    return "manual-nr-not-found";
        case refusal::nr_request_ambiguous:  return "manual-nr-not-unique";
        default:                             return "unknown";
        }
    }

    // Enumeration only fills the diagnostic table. No policy reads VRAM,
    // outputs, name, SubSysId or Revision; they stay in the log for triage.
    bool enumerate_table_locked(state &S)
    {
        IDXGIFactory4 *factory = nullptr;
        const HRESULT hr = CreateDXGIFactory2(0, __uuidof(IDXGIFactory4),
                                              reinterpret_cast<void **>(&factory));
        if (FAILED(hr) || factory == nullptr)
        {
            char line[192];
            snprintf(line, sizeof line,
                     "[MGPU][T2] CreateDXGIFactory2 hr=0x%08X - enumeration impossible this pass; "
                     "selection deferred until a later device event retries", (unsigned)hr);
            mgpu::diag::error(line);
            if (factory != nullptr) factory->Release();
            return false;
        }

        S.table.clear();
        for (UINT i = 0;; ++i)
        {
            IDXGIAdapter1 *ad1 = nullptr;
            if (FAILED(factory->EnumAdapters1(i, &ad1)))
                break;
            entry e;
            e.adapter = ad1;
            DXGI_ADAPTER_DESC1 d{};
            ad1->GetDesc1(&d);
            e.luid = d.AdapterLuid;
            e.flags = d.Flags;
            e.vendor_id = d.VendorId;
            e.device_id = d.DeviceId;
            e.subsys_id = d.SubSysId;
            e.revision = d.Revision;
            e.dedicated_vram = static_cast<UINT64>(d.DedicatedVideoMemory);

            // Diagnostic only. In particular it does not tell which adapter
            // owns a cable or which display is active.
            IDXGIAdapter *ad0 = nullptr;
            if (SUCCEEDED(ad1->QueryInterface(__uuidof(IDXGIAdapter),
                                              reinterpret_cast<void **>(&ad0))))
            {
                IDXGIOutput *out = nullptr;
                while (SUCCEEDED(ad0->EnumOutputs(e.outputs, &out)))
                {
                    out->Release();
                    ++e.outputs;
                }
                ad0->Release();
            }

            // Diagnostic only: this process's local-segment usage. Not a rule.
            IDXGIAdapter3 *ad3 = nullptr;
            if (SUCCEEDED(ad1->QueryInterface(__uuidof(IDXGIAdapter3),
                                              reinterpret_cast<void **>(&ad3))))
            {
                DXGI_QUERY_VIDEO_MEMORY_INFO vmem{};
                if (SUCCEEDED(ad3->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &vmem)))
                {
                    e.has_vmem_info = true;
                    e.vram_budget = vmem.Budget;
                    e.vram_current_usage = vmem.CurrentUsage;
                    e.vram_avail_reservation = vmem.AvailableForReservation;
                    e.vram_cur_reservation = vmem.CurrentReservation;
                }
                ad3->Release();
            }

            WideCharToMultiByte(CP_UTF8, 0, d.Description, -1, e.desc, 127, nullptr, nullptr);
            e.desc[127] = '\0';
            S.table.push_back(e);

            unsigned dv[4] = {0, 0, 0, 0};
            LARGE_INTEGER umd{};
            if (SUCCEEDED(ad1->CheckInterfaceSupport(__uuidof(IDXGIDevice), &umd)))
            {
                dv[0] = (unsigned)((umd.QuadPart >> 48) & 0xFFFF);
                dv[1] = (unsigned)((umd.QuadPart >> 32) & 0xFFFF);
                dv[2] = (unsigned)((umd.QuadPart >> 16) & 0xFFFF);
                dv[3] = (unsigned)( umd.QuadPart        & 0xFFFF);
            }

            char line[512];
            snprintf(line, sizeof line,
                     "[MGPU][T2] adapter[%u] driver=%u.%u.%u.%u luid=0x%08X-0x%08X flags=0x%X vendor=0x%04X "
                     "device=0x%04X dedicated_vram=%lluMB outputs=%u desc=\"%s\"",
                     i, dv[0], dv[1], dv[2], dv[3],
                     (unsigned)e.luid.HighPart, (unsigned)e.luid.LowPart,
                     (unsigned)e.flags, (unsigned)e.vendor_id, (unsigned)e.device_id,
                     (unsigned long long)(e.dedicated_vram / (1024ull * 1024ull)),
                     (unsigned)e.outputs, e.desc);
            mgpu::diag::info(line);
            if (e.has_vmem_info)
            {
                snprintf(line, sizeof line,
                         "[MGPU][T2] adapter[%u] vmem(local) budget=%lluMB current_usage=%lluMB "
                         "avail_reservation=%lluMB current_reservation=%lluMB "
                         "(diagnostic only - this process's usage on this adapter)",
                         i,
                         (unsigned long long)(e.vram_budget / (1024ull * 1024ull)),
                         (unsigned long long)(e.vram_current_usage / (1024ull * 1024ull)),
                         (unsigned long long)(e.vram_avail_reservation / (1024ull * 1024ull)),
                         (unsigned long long)(e.vram_cur_reservation / (1024ull * 1024ull)));
                mgpu::diag::info(line);
            }
        }

        factory->Release();
        if (S.table.empty())
        {
            mgpu::diag::error("[MGPU][T2] zero adapters enumerated - no selection possible; "
                              "a later device event will retry");
            return false;
        }
        S.table_enumerated = true;
        return true;
    }

    void try_select_locked(state &S)
    {
        if (S.decided) return;
        if (!S.result.game_luid_from_swapchain) return;
        if (!S.table_enumerated) return;

        const LUID game = S.result.game_luid;
        char line[1200];

        const override_keys ov = read_override_keys();
        const bool manual = ov.spec.enabled && !ov.malformed;
        if (!ov.file_present)
            mgpu::diag::info("[MGPU][T2p] launcher override absent (mgpu.selection.ini not found) -> automatic selection");
        else if (ov.malformed)
        {
            snprintf(line, sizeof line,
                     "[MGPU][T2] REFUSING: bad launcher override in mgpu.selection.ini: %s. "
                     "Fix the file or remove it for automatic selection.", ov.why);
            mgpu::diag::error(line);
        }
        else if (manual)
        {
            char nr[32];
            format_bus(ov.spec.nr, nr, sizeof nr);
            if (ov.spec.has_render)
            {
                char rr[32];
                format_bus(ov.spec.render, rr, sizeof rr);
                snprintf(line, sizeof line,
                         "[MGPU][T2p] launcher override ACTIVE: RenderBus=%s NRBus=%s", rr, nr);
            }
            else
                snprintf(line, sizeof line,
                         "[MGPU][T2p] launcher override ACTIVE: NRBus=%s (RenderBus omitted; actual render adapter will be checked for physical identity)",
                         nr);
            mgpu::diag::info(line);
        }
        else
        {
            if (ov.ignored_disabled_keys)
                mgpu::diag::warn("[MGPU][T2p] mgpu.selection.ini: Override=0 - bus keys are ignored and the automatic policy runs");
            mgpu::diag::info("[MGPU][T2p] launcher override DISABLED (Override=0) -> automatic selection");
        }

        // Resolve the game's row first.  If it is the display-only alias of a
        // physical GPU, the render-specific KMT address is the physical BDF
        // that "other physical NVIDIA adapter" must exclude.  Keep the
        // ordinary proof for every candidate row: only a real physical row
        // may be chosen as the NR card (a display alias is never a second GPU).
        pci_address game_render_addr{};
        pci_proof game_render_proof = pci_proof::unknown;
        bool game_render_alias = false;
        for (const entry &ge : S.table)
        {
            if (!luid_eq(ge.luid, game)) continue;
            const bool gs = (ge.flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0 || ge.vendor_id == 0x1414;
            if (!gs)
            {
                game_render_proof = query_bus_address(game, game_render_addr);
                pci_address ra{};
                const pci_proof rp = query_render_bus_address(game, ra);
                if (rp == pci_proof::verified)
                {
                    if (game_render_proof != pci_proof::verified || ra != game_render_addr)
                        game_render_alias = true;
                    game_render_addr = ra;
                    game_render_proof = rp;
                }
            }
            break;
        }

        std::vector<choice_input> policy;
        policy.reserve(S.table.size());
        for (size_t i = 0; i < S.table.size(); ++i)
        {
            const entry &e = S.table[i];
            const bool is_software = (e.flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0 || e.vendor_id == 0x1414;
            const bool neural_capable = e.vendor_id == 0x10DE;
            pci_address addr{};
            pci_proof proof = pci_proof::unknown;
            if (luid_eq(e.luid, game) && !is_software)
            {
                addr = game_render_addr;
                proof = game_render_proof;
            }
            else
                proof = query_bus_address(e.luid, addr);
            policy.push_back({e.luid, is_software, neural_capable, proof, addr});

            char bus[32] = "none";
            if (proof == pci_proof::verified) format_bus(addr, bus, sizeof bus);
            else if (proof == pci_proof::unknown) snprintf(bus, sizeof bus, "unknown");

            if (luid_eq(e.luid, game))
            {
                if (game_render_alias)
                {
                    char rr[32];
                    format_bus(game_render_addr, rr, sizeof rr);
                    snprintf(line, sizeof line,
                             "[MGPU][T2p] render adapter[%zu] luid=0x%08X-0x%08X is a display alias; "
                             "KMTQAITYPE_ADAPTERADDRESS_RENDER resolves the physical render card to bus=%s",
                             i, (unsigned)e.luid.HighPart, (unsigned)e.luid.LowPart, rr);
                    mgpu::diag::info(line);
                }
                snprintf(line, sizeof line,
                         "[MGPU][T2p] render adapter[%zu] luid=0x%08X-0x%08X desc=\"%s\" software=%s "
                         "pci=%s bus=%s%s",
                         i, (unsigned)e.luid.HighPart, (unsigned)e.luid.LowPart, e.desc,
                         is_software ? "YES" : "no", proof_name(proof), bus,
                         game_render_alias ? " (render-specific identity)" : "");
                mgpu::diag::info(line);
                if (!is_software && !neural_capable)
                    mgpu::diag::info("[MGPU][T2] game render adapter is physical but not NVIDIA - "
                                     "valid as the render role; it does not enter the NR candidate set");
            }

            if (is_software)
            {
                snprintf(line, sizeof line,
                         "[MGPU][T2] adapter[%zu] rejected as software (flags=0x%X vendor=0x%04X)",
                         i, (unsigned)e.flags, (unsigned)e.vendor_id);
                mgpu::diag::info(line);
                continue;
            }
            if (luid_eq(e.luid, game))
                continue;

            const bool same_render_bdf = proof == pci_proof::verified &&
                game_render_proof == pci_proof::verified && addr == game_render_addr;
            snprintf(line, sizeof line,
                     "[MGPU][T2c] nr candidate adapter[%zu] luid=0x%08X-0x%08X desc=\"%s\" "
                     "vendor=0x%04X neural_capable=%s pci=%s bus=%s eligible=%s",
                     i, (unsigned)e.luid.HighPart, (unsigned)e.luid.LowPart, e.desc,
                     (unsigned)e.vendor_id, neural_capable ? "YES" : "no",
                     proof_name(proof), bus,
                     (neural_capable && proof == pci_proof::verified && !same_render_bdf) ? "YES" : "NO");
            mgpu::diag::info(line);
        }

        choice_result choice;
        if (ov.malformed)
            choice.why = refusal::bad_input;
        else
            choice = choose_adapter(policy.data(), policy.size(), game, manual ? &ov.spec : nullptr);

        const char *rule = nullptr;
        if (choice.valid)
        {
            const size_t sel = choice.selected_index;
            const entry &e = S.table[sel];
            rule = choice.by == decision::manual
                ? "manual mgpu.selection.ini: render is physical; requested NRBus matched exactly one other physical NVIDIA adapter"
                : "automatic: render is a physical PCI device; the only other physical NVIDIA adapter";
            for (size_t gi = 0; gi < S.table.size(); ++gi)
            {
                if (!luid_eq(S.table[gi].luid, game)) continue;
                IDXGIAdapter3 *ga3 = nullptr;
                if (SUCCEEDED(S.table[gi].adapter->QueryInterface(__uuidof(IDXGIAdapter3),
                                                                  reinterpret_cast<void **>(&ga3))))
                    S.game_ad3 = ga3;
                break;
            }
            for (size_t i = 0; i < S.table.size(); ++i)
            {
                if (i != sel)
                {
                    S.table[i].adapter->Release();
                    S.table[i].adapter = nullptr;
                }
            }
            S.result.valid = true;
            S.result.selected_luid = e.luid;
            S.result.selected_index = static_cast<UINT>(sel);
            S.result.selected_outputs = e.outputs;
            S.result.game_outputs = 0;
            for (size_t gj = 0; gj < S.table.size(); ++gj)
                if (luid_eq(S.table[gj].luid, game))
                { S.result.game_outputs = S.table[gj].outputs; break; }
            strncpy(S.result.selected_desc, e.desc, sizeof S.result.selected_desc - 1);
            S.result.selected_desc[sizeof S.result.selected_desc - 1] = '\0';
            S.result.rule = rule;
            S.result.selected_adapter = e.adapter;

            snprintf(line, sizeof line,
                     "[MGPU][T2p] decision=%s selected=adapter[%zu] luid=0x%08X-0x%08X | "
                     "nr_candidates=%zu nr_matches=%zu",
                     decision_name(choice.by), sel,
                     (unsigned)e.luid.HighPart, (unsigned)e.luid.LowPart,
                     choice.nr_candidates, choice.nr_matches);
            mgpu::diag::info(line);
            snprintf(line, sizeof line,
                     "[MGPU][T2] SELECTED adapter[%u] luid=0x%08X-0x%08X desc=\"%s\" outputs=%u "
                     "rule=\"%s\" | game luid=0x%08X-0x%08X (source: swapchain)",
                     (unsigned)sel, (unsigned)e.luid.HighPart, (unsigned)e.luid.LowPart,
                     e.desc, (unsigned)e.outputs, rule,
                     (unsigned)game.HighPart, (unsigned)game.LowPart);
            mgpu::diag::info(line);
        }
        else
        {
            snprintf(line, sizeof line,
                     "[MGPU][T2p] decision=none refused=%s nr_candidates=%zu nr_matches=%zu "
                     "manual=%s | game luid=0x%08X-0x%08X",
                     refusal_name(choice.why), choice.nr_candidates, choice.nr_matches,
                     manual ? "requested" : "off", (unsigned)game.HighPart, (unsigned)game.LowPart);
            mgpu::diag::error(line);

            if (!ov.malformed)
            {
                switch (choice.why)
                {
                case refusal::game_luid_missing:
                    mgpu::diag::error("[MGPU][T2] REFUSING: swapchain-derived game LUID matches no enumerated adapter; selecting nothing rather than guessing");
                    break;
                case refusal::render_not_physical:
                    mgpu::diag::error("[MGPU][T2] REFUSING: the render adapter is software or has no verified PCI address; a real physical renderer is required (KMT unknown is not physical)");
                    break;
                case refusal::render_mismatch:
                    mgpu::diag::error("[MGPU][T2] REFUSING: RenderBus in mgpu.selection.ini does not match the actual game render adapter. Make the launcher pin the game to that card first; no fallback");
                    break;
                case refusal::nr_missing:
                    mgpu::diag::error("[MGPU][T2] REFUSING: no other verified physical NVIDIA adapter exists for NR");
                    break;
                case refusal::nr_ambiguous:
                    mgpu::diag::error("[MGPU][T2] REFUSING: more than one other physical NVIDIA adapter exists; automatic mode will not guess. A launcher may opt in with mgpu.selection.ini Override=1 and NRBus=bus:device:function, using the [T2c] buses above");
                    break;
                case refusal::nr_request_missing:
                    mgpu::diag::error("[MGPU][T2] REFUSING: the requested NRBus does not identify any other eligible physical NVIDIA adapter; no automatic fallback");
                    break;
                case refusal::nr_request_ambiguous:
                    mgpu::diag::error("[MGPU][T2] REFUSING: the requested NRBus matches more than one physical adapter entry; fix the machine topology, no fallback");
                    break;
                default:
                    mgpu::diag::error("[MGPU][T2] REFUSING: selection policy rejected the request; no adapter selected");
                    break;
                }
            }

            for (entry &e : S.table)
            {
                if (e.adapter != nullptr) e.adapter->Release();
                e.adapter = nullptr;
            }
            S.result.valid = false;
            S.result.rule = rule != nullptr ? rule : "none";
        }

        S.decided = true;
        SetEvent(S.ready);
    }
}

void on_device(::reshade::api::device *device)
{
    ensure_init();
    auto &S = st();

    LUID luid{};
    bool is_d3d12 = false;
    if (device != nullptr &&
        device->get_api() == ::reshade::api::device_api::d3d12 &&
        reinterpret_cast<ID3D12Device *>(device->get_native()) != nullptr)
    {
        luid = reinterpret_cast<ID3D12Device *>(device->get_native())->GetAdapterLuid();
        is_d3d12 = true;
    }

    std::lock_guard<std::mutex> lk(S.cs);
    if (is_d3d12 && !S.provisional_known)
    {
        S.provisional_known = true;
        S.provisional_luid = luid;
        S.result.game_luid = luid;
        S.result.game_luid_known = true;
        S.result.game_luid_from_swapchain = false;
        char line[320];
        snprintf(line, sizeof line,
                 "[MGPU][T2] init_device luid=0x%08X-0x%08X captured as PROVISIONAL game luid "
                 "(not trusted; the swapchain-derived luid overrides it)",
                 (unsigned)luid.HighPart, (unsigned)luid.LowPart);
        mgpu::diag::info(line);
    }
    else if (is_d3d12)
    {
        log_device_luid("init_device (subsequent)", device);
    }
    else
    {
        mgpu::diag::info("[MGPU][T2] init_device: not a d3d12 device - ignored for selection");
    }

    if (!S.table_enumerated)
        enumerate_table_locked(S);
    try_select_locked(S);
}

void on_swapchain(::reshade::api::swapchain *swapchain, bool resize)
{
    ensure_init();
    if (swapchain == nullptr) return;
    st().last_sc_ms.store(GetTickCount64(), std::memory_order_relaxed);
    ::reshade::api::device *dev = swapchain->get_device();
    ID3D12Device *dev12 = nullptr;
    if (dev != nullptr &&
        dev->get_api() == ::reshade::api::device_api::d3d12 &&
        reinterpret_cast<ID3D12Device *>(dev->get_native()) != nullptr)
        dev12 = reinterpret_cast<ID3D12Device *>(dev->get_native());
    if (dev12 == nullptr)
    {
        const unsigned n = st().non_d3d12_sc.fetch_add(1, std::memory_order_relaxed) + 1;
        if (n == 1)
            mgpu::diag::warn("[MGPU][T2] init_swapchain: the swapchain's device is not d3d12 - this "
                             "event establishes no game luid");
        return;
    }

    const LUID luid = dev12->GetAdapterLuid();
    auto &S = st();
    std::lock_guard<std::mutex> lk(S.cs);

    if (!S.result.game_luid_from_swapchain || luid_eq(luid, S.result.game_luid))
    {
        S.last_game_sc_ms.store(GetTickCount64(), std::memory_order_relaxed);
        S.game_sc_events.fetch_add(1, std::memory_order_relaxed);
    }

    if (S.result.game_luid_from_swapchain)
    {
        char line[320];
        snprintf(line, sizeof line,
                 "[MGPU][T2] init_swapchain%s luid=0x%08X-0x%08X - game luid already established; not re-selecting",
                 resize ? " (resize)" : "",
                 (unsigned)luid.HighPart, (unsigned)luid.LowPart);
        mgpu::diag::info(line);
        return;
    }

    S.result.game_luid = luid;
    S.result.game_luid_known = true;
    S.result.game_luid_from_swapchain = true;
    {
        char line[320];
        snprintf(line, sizeof line,
                 "[MGPU][T2] init_swapchain%s: swapchain-derived game luid=0x%08X-0x%08X established "
                 "(the device CreateSwapChainForHwnd was called on)%s",
                 resize ? " [first event was a resize]" : "",
                 (unsigned)luid.HighPart, (unsigned)luid.LowPart,
                 S.provisional_known ? " - overrides the provisional init_device value"
                                     : " - no provisional value had been captured");
        mgpu::diag::info(line);
        if (S.provisional_known && !luid_eq(S.provisional_luid, luid))
        {
            snprintf(line, sizeof line,
                     "[MGPU][T2] WARNING: provisional init_device luid differs from the swapchain-derived luid; the swapchain value wins");
            mgpu::diag::warn(line);
        }
    }

    if (!S.table_enumerated)
        enumerate_table_locked(S);
    try_select_locked(S);
}

void note_game_luid_d3d11(unsigned long long luid_low, long luid_high)
{
    ensure_init();
    LUID luid{};
    luid.LowPart = (DWORD)luid_low;
    luid.HighPart = (LONG)luid_high;
    auto &S = st();
    std::lock_guard<std::mutex> lk(S.cs);
    if (S.result.game_luid_from_swapchain)
    {
        char line[320];
        snprintf(line, sizeof line,
                 "[MGPU][T2] dx11 producer luid=0x%08X-0x%08X - game luid already established; not re-selecting",
                 (unsigned)luid.HighPart, (unsigned)luid.LowPart);
        mgpu::diag::info(line);
        return;
    }
    S.result.game_luid = luid;
    S.result.game_luid_known = true;
    S.result.game_luid_from_swapchain = true;
    mgpu::diag::info("[MGPU][T2] dx11 producer: game luid established from the game's D3D11 device adapter");
    if (!S.table_enumerated)
        enumerate_table_locked(S);
    try_select_locked(S);
}

void shutdown()
{
    auto &S = st();
    std::lock_guard<std::mutex> lk(S.cs);
    if (S.result.selected_adapter != nullptr)
    {
        static_cast<IDXGIAdapter1 *>(S.result.selected_adapter)->Release();
        S.result.selected_adapter = nullptr;
    }
    if (S.ready != nullptr)
        ResetEvent(S.ready);
    if (S.game_ad3 != nullptr) { S.game_ad3->Release(); S.game_ad3 = nullptr; }
}

HANDLE ready_event()
{
    ensure_init();
    return st().ready;
}

void get_selection(selection_result &out)
{
    auto &S = st();
    std::lock_guard<std::mutex> lk(S.cs);
    out = S.result;
}

unsigned long long ms_since_last_swapchain_event()
{
    ensure_init();
    const unsigned long long t = st().last_sc_ms.load(std::memory_order_relaxed);
    if (t == 0) return 0;
    const unsigned long long now = GetTickCount64();
    return (now > t) ? (now - t) : 0;
}

unsigned long long ms_since_last_game_swapchain_event()
{
    ensure_init();
    const unsigned long long t = st().last_game_sc_ms.load(std::memory_order_relaxed);
    if (t == 0) return ~0ull;
    const unsigned long long now = GetTickCount64();
    return (now > t) ? (now - t) : 0;
}

unsigned game_swapchain_events()
{
    ensure_init();
    return st().game_sc_events.load(std::memory_order_relaxed);
}

bool game_adapter_vmem(unsigned long long &budget, unsigned long long &usage)
{
    ensure_init();
    auto &S = st();
    std::lock_guard<std::mutex> lk(S.cs);
    if (!S.result.game_luid_known) return false;
    if (S.game_ad3 == nullptr) return false;
    DXGI_QUERY_VIDEO_MEMORY_INFO vmem{};
    if (FAILED(S.game_ad3->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &vmem)))
        return false;
    budget = vmem.Budget;
    usage = vmem.CurrentUsage;
    return true;
}

unsigned non_d3d12_swapchain_events()
{
    ensure_init();
    return st().non_d3d12_sc.load(std::memory_order_relaxed);
}

void log_device_luid(const char *event, ::reshade::api::device *device)
{
    LUID luid{};
    bool have = false;
    if (device != nullptr && device->get_api() == ::reshade::api::device_api::d3d12)
    {
        if (auto *dev12 = reinterpret_cast<ID3D12Device *>(device->get_native()))
        {
            luid = dev12->GetAdapterLuid();
            have = true;
        }
    }
    char line[256];
    if (have)
        snprintf(line, sizeof line, "[MGPU][T3] %s luid=0x%08X-0x%08X",
                 event, (unsigned)luid.HighPart, (unsigned)luid.LowPart);
    else
        snprintf(line, sizeof line, "[MGPU][T3] %s (non-d3d12 device)", event);
    mgpu::diag::info(line);
}
}
