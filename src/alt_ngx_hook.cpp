// MGPU Bridge - R377 (0.5.1 discovery): the alternative NGX route. See alt_ngx_hook.hpp.
// Method and original code: N01950 (ngx_hook.cpp of the PR "non-native frame generation").
#include <windows.h>
#include <d3d11.h>
#include <d3d12.h>
#include <intrin.h>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <utility>
#include <vector>

#include "alt_ngx_hook.hpp"
#include "calibrator.hpp"
#include "diag.hpp"
#include "mgpu_ini_parser.hpp"

#if defined(MGPU_ALT_HOOKS)
#include "safetyhook.hpp"
#include "../ext/ngx/nvsdk_ngx.h"
#endif

namespace mgpu
{
namespace altngx
{
namespace
{
std::atomic<bool> g_want{false};
std::atomic<bool> g_live{false};
std::atomic<bool> g_busy{false};
std::atomic<unsigned long long> g_last_scan_ms{0};
std::atomic<int> g_tries{0};
thread_local bool t_own_as_game = false;

bool key_is_one()
{
    static const int anchor = 0;
    HMODULE hm = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(&anchor), &hm)) return false;
    wchar_t mod[MAX_PATH];
    const DWORD len = GetModuleFileNameW(hm, mod, MAX_PATH);
    if (len == 0 || len >= MAX_PATH) return false;
    wchar_t *slash = wcsrchr(mod, L'\\');
    if (slash == nullptr) return false;
    slash[1] = L'\0';
    wchar_t path[MAX_PATH];
    _snwprintf_s(path, MAX_PATH, _TRUNCATE, L"%lsmgpu.ini", mod);
    FILE *f = nullptr;
    if (_wfopen_s(&f, path, L"rb") != 0 || f == nullptr) return false;
    std::vector<char> buf(mgpu::config::MAX_BYTES + 2u, '\0');
    const size_t got = fread(buf.data(), 1, mgpu::config::MAX_BYTES + 1u, f);
    fclose(f);
    if (got > mgpu::config::MAX_BYTES) return false;
    buf[got] = '\0';
    const char *v = mgpu::config::find(buf.data(), got, "NgxHook");
    return v != nullptr && atoi(v) == 1;
}

#if defined(MGPU_ALT_HOOKS)
// [NGX-TABLE 2026-12-27] The D3D11 and D3D12 entry points are separate
// exports with the same logical shape; _C is the SDK's alternate Evaluate
// signature (same ABI pointers, only the callback typedef differs), present
// only in some runtimes. We hook Create/Evaluate/Release and optional _C.
using pf_create12 = NVSDK_NGX_Result (NVSDK_CONV *)(ID3D12GraphicsCommandList *, NVSDK_NGX_Feature,
                                                    NVSDK_NGX_Parameter *, NVSDK_NGX_Handle **);
using pf_eval12 = NVSDK_NGX_Result (NVSDK_CONV *)(ID3D12GraphicsCommandList *, const NVSDK_NGX_Handle *,
                                                  const NVSDK_NGX_Parameter *, void *);
using pf_create11 = NVSDK_NGX_Result (NVSDK_CONV *)(ID3D11DeviceContext *, NVSDK_NGX_Feature,
                                                    NVSDK_NGX_Parameter *, NVSDK_NGX_Handle **);
using pf_eval11 = NVSDK_NGX_Result (NVSDK_CONV *)(ID3D11DeviceContext *, const NVSDK_NGX_Handle *,
                                                  const NVSDK_NGX_Parameter *, void *);
using pf_release = NVSDK_NGX_Result (NVSDK_CONV *)(NVSDK_NGX_Handle *);

// One row per official app-side NGX module, plus the driver core as fallback.
// _nvngx.dll is last: the game usually calls the app-level nvngx_dlss*.dll
// exports; a process may load several rows and every loaded row is hooked.
constexpr int kMaxModules = 5;
const wchar_t *const kWNames[kMaxModules] = {
    L"nvngx_dlss.dll", L"nvngx_dlssg.dll", L"nvngx_dlssd.dll", L"nvngx.dll", L"_nvngx.dll"};
const char *const kNames[kMaxModules] = {
    "nvngx_dlss.dll", "nvngx_dlssg.dll", "nvngx_dlssd.dll", "nvngx.dll", "_nvngx.dll"};

enum
{
    K_CREATE12 = 0, K_EVAL12, K_EVALC12, K_RELEASE12,
    K_CREATE11, K_EVAL11, K_EVALC11, K_RELEASE11, K_COUNT
};
struct module_slot
{
    safetyhook::InlineHook h[K_COUNT];
    void *addr[K_COUNT] = {};
    void *tramp[K_COUNT] = {};
    bool installed = false;
    bool missing_said = false;
};
module_slot g_slots[kMaxModules];

uintptr_t g_self_lo = 0, g_self_hi = 0;   // the bridge's own image: its NGX calls are not the game's
// [ARM 2026-12-06] ONE EXCEPTION, AND IT IS THE WHOLE POINT OF THIS ARM.
// The self-bypass keeps the bridge's OWN neural calls (the NR stage, on the second card, with its own parameter
// block) from overwriting the game's contract. It must not also hide the SR evaluate that the replacement point
// makes on the GAME's device with the GAME's four resources: that call is indistinguishable from a native
// title's, and the capture (table + R106 vectors + R376 depth) is written for exactly it. Set around that one
// call in fsr2_dlss.cpp; cleared immediately after. Thread-local: the detour runs on the caller's thread.
thread_local int t_in_original = 0;   // a hooked original is already on this thread's stack: pass nested calls through

std::atomic<unsigned long long> g_n_create{0}, g_n_eval{0}, g_n_release{0}, g_n_own{0}, g_n_late_latch{0};
std::atomic<unsigned long long> g_n_eval12{0}, g_n_eval11{0}, g_n_evalc{0};

// Features whose CREATE went through the hook (N01950's registry). A handle that is not here was created
// before the hook was live; only such a handle is a candidate for the late latch below.
constexpr int kMaxFeatures = 8;
std::atomic<unsigned long long> g_reg_handle[kMaxFeatures]{};

bool reg_has(unsigned long long h)
{
    for (int i = 0; i < kMaxFeatures; ++i)
        if (g_reg_handle[i].load(std::memory_order_relaxed) == h) return true;
    return false;
}
void reg_add(unsigned long long h)
{
    if (h == 0ull || reg_has(h)) return;
    for (int i = 0; i < kMaxFeatures; ++i)
    {
        unsigned long long expect = 0ull;
        if (g_reg_handle[i].compare_exchange_strong(expect, h, std::memory_order_relaxed)) return;
    }
}
void reg_del(unsigned long long h)
{
    for (int i = 0; i < kMaxFeatures; ++i)
    {
        unsigned long long expect = h;
        if (g_reg_handle[i].compare_exchange_strong(expect, 0ull, std::memory_order_relaxed)) return;
    }
}

inline bool own_call(void *ret)
{
    if (t_own_as_game) return false;   // [ARM 2026-12-06] our SR evaluate is a game-style call
    const uintptr_t ra = reinterpret_cast<uintptr_t>(ret);
    return ra >= g_self_lo && ra < g_self_hi;
}

struct nested_guard
{
    nested_guard() { ++t_in_original; }
    ~nested_guard() { --t_in_original; }
};

// One detour borrows the exact trampoline of its own (module, export) slot for
// the calibrator's forward call. This is what allows several NGX modules to be
// hooked at once: a process-wide "the real EvaluateFeature" would send module
// B's call into module A's trampoline.
struct originals_guard
{
    explicit originals_guard(int slot, bool is11, void *eval_override)
    {
        module_slot &s = g_slots[slot];
        mgpu::calibrator::external_originals o{
            s.tramp[K_CREATE12], s.tramp[K_EVAL12], s.tramp[K_RELEASE12],
            s.tramp[K_CREATE11], s.tramp[K_EVAL11], s.tramp[K_RELEASE11]};
        if (eval_override != nullptr)
        {
            if (is11) o.evaluate11 = eval_override;
            else o.evaluate12 = eval_override;
        }
        mgpu::calibrator::external_use_originals(o);
        ++t_in_original;
    }
    ~originals_guard()
    {
        mgpu::calibrator::external_clear_originals();
        --t_in_original;
    }
};

void consider_late_latch(const NVSDK_NGX_Handle *h, const NVSDK_NGX_Parameter *p)
{
    const unsigned long long hv = (unsigned long long)(uintptr_t)h;
    if (p == nullptr || hv == 0ull || reg_has(hv) || mgpu::calibrator::external_scene_known(hv)) return;
    NVSDK_NGX_Parameter *q = const_cast<NVSDK_NGX_Parameter *>(p);
    void *pr = nullptr;
    const bool is_fg = q->Get("DLSSG.Backbuffer", &pr) == NVSDK_NGX_Result_Success;
    pr = nullptr;
    const bool has_depth = q->Get(NVSDK_NGX_Parameter_Depth, &pr) == NVSDK_NGX_Result_Success && pr != nullptr;
    pr = nullptr;
    const bool has_mv = q->Get(NVSDK_NGX_Parameter_MotionVectors, &pr) == NVSDK_NGX_Result_Success && pr != nullptr;
    if (is_fg || (!has_depth && !has_mv)) return;
    mgpu::calibrator::external_note_scene(hv);
    if (g_n_late_latch.fetch_add(1ull, std::memory_order_relaxed) == 0ull)
    {
        char l[300];
        snprintf(l, sizeof l, "[MGPU][R377] late latch: feature 0x%llx was created before the hook was live; its "
                 "evaluate carries %s%s and is not frame generation, so it is taken as the scene feature.",
                 hv, has_depth ? "depth " : "", has_mv ? "vectors" : "");
        mgpu::diag::info(l);
    }
}

template<int S>
NVSDK_NGX_Result NVSDK_CONV det_create12(ID3D12GraphicsCommandList *cmd, NVSDK_NGX_Feature id,
                                         NVSDK_NGX_Parameter *params, NVSDK_NGX_Handle **out)
{
    if (t_in_original > 0 || own_call(_ReturnAddress()))
    {
        if (t_in_original == 0) g_n_own.fetch_add(1ull, std::memory_order_relaxed);
        nested_guard ng;
        return reinterpret_cast<pf_create12>(g_slots[S].tramp[K_CREATE12])(cmd, id, params, out);
    }
    g_n_create.fetch_add(1ull, std::memory_order_relaxed);
    originals_guard og(S, false, nullptr);
    const NVSDK_NGX_Result r = (NVSDK_NGX_Result)mgpu::calibrator::external_create((void *)cmd, (int)id,
                                                                                   (void *)params, (void **)out);
    if (r == NVSDK_NGX_Result_Success && out != nullptr && *out != nullptr)
        reg_add((unsigned long long)(uintptr_t)*out);
    return r;
}

template<int S>
NVSDK_NGX_Result NVSDK_CONV det_eval12(ID3D12GraphicsCommandList *cmd, const NVSDK_NGX_Handle *h,
                                       const NVSDK_NGX_Parameter *p, void *cb)
{
    if (t_in_original > 0 || own_call(_ReturnAddress()))
    {
        if (t_in_original == 0) g_n_own.fetch_add(1ull, std::memory_order_relaxed);
        nested_guard ng;
        return reinterpret_cast<pf_eval12>(g_slots[S].tramp[K_EVAL12])(cmd, h, p, cb);
    }
    g_n_eval.fetch_add(1ull, std::memory_order_relaxed);
    g_n_eval12.fetch_add(1ull, std::memory_order_relaxed);
    consider_late_latch(h, p);
    originals_guard og(S, false, g_slots[S].tramp[K_EVAL12]);
    return (NVSDK_NGX_Result)mgpu::calibrator::external_evaluate((void *)cmd, (const void *)h, (const void *)p, cb);
}

template<int S>
NVSDK_NGX_Result NVSDK_CONV det_evalc12(ID3D12GraphicsCommandList *cmd, const NVSDK_NGX_Handle *h,
                                        const NVSDK_NGX_Parameter *p, void *cb)
{
    if (t_in_original > 0 || own_call(_ReturnAddress()))
    {
        if (t_in_original == 0) g_n_own.fetch_add(1ull, std::memory_order_relaxed);
        nested_guard ng;
        return reinterpret_cast<pf_eval12>(g_slots[S].tramp[K_EVALC12])(cmd, h, p, cb);
    }
    g_n_eval.fetch_add(1ull, std::memory_order_relaxed);
    g_n_evalc.fetch_add(1ull, std::memory_order_relaxed);
    consider_late_latch(h, p);
    originals_guard og(S, false, g_slots[S].tramp[K_EVALC12]);
    return (NVSDK_NGX_Result)mgpu::calibrator::external_evaluate((void *)cmd, (const void *)h, (const void *)p, cb);
}

template<int S>
NVSDK_NGX_Result NVSDK_CONV det_release12(NVSDK_NGX_Handle *h)
{
    if (t_in_original > 0 || own_call(_ReturnAddress()))
    {
        if (t_in_original == 0) g_n_own.fetch_add(1ull, std::memory_order_relaxed);
        nested_guard ng;
        return reinterpret_cast<pf_release>(g_slots[S].tramp[K_RELEASE12])(h);
    }
    g_n_release.fetch_add(1ull, std::memory_order_relaxed);
    reg_del((unsigned long long)(uintptr_t)h);
    originals_guard og(S, false, nullptr);
    return (NVSDK_NGX_Result)mgpu::calibrator::external_release((void *)h);
}

template<int S>
NVSDK_NGX_Result NVSDK_CONV det_create11(ID3D11DeviceContext *ctx, NVSDK_NGX_Feature id,
                                         NVSDK_NGX_Parameter *params, NVSDK_NGX_Handle **out)
{
    if (t_in_original > 0 || own_call(_ReturnAddress()))
    {
        if (t_in_original == 0) g_n_own.fetch_add(1ull, std::memory_order_relaxed);
        nested_guard ng;
        return reinterpret_cast<pf_create11>(g_slots[S].tramp[K_CREATE11])(ctx, id, params, out);
    }
    g_n_create.fetch_add(1ull, std::memory_order_relaxed);
    originals_guard og(S, true, nullptr);
    const NVSDK_NGX_Result r = (NVSDK_NGX_Result)mgpu::calibrator::external_create11((void *)ctx, (int)id,
                                                                                     (void *)params, (void **)out);
    if (r == NVSDK_NGX_Result_Success && out != nullptr && *out != nullptr)
        reg_add((unsigned long long)(uintptr_t)*out);
    return r;
}

template<int S>
NVSDK_NGX_Result NVSDK_CONV det_eval11(ID3D11DeviceContext *ctx, const NVSDK_NGX_Handle *h,
                                       const NVSDK_NGX_Parameter *p, void *cb)
{
    if (t_in_original > 0 || own_call(_ReturnAddress()))
    {
        if (t_in_original == 0) g_n_own.fetch_add(1ull, std::memory_order_relaxed);
        nested_guard ng;
        return reinterpret_cast<pf_eval11>(g_slots[S].tramp[K_EVAL11])(ctx, h, p, cb);
    }
    g_n_eval.fetch_add(1ull, std::memory_order_relaxed);
    g_n_eval11.fetch_add(1ull, std::memory_order_relaxed);
    consider_late_latch(h, p);
    originals_guard og(S, true, g_slots[S].tramp[K_EVAL11]);
    return (NVSDK_NGX_Result)mgpu::calibrator::external_evaluate11((void *)ctx, (const void *)h, (const void *)p, cb);
}

template<int S>
NVSDK_NGX_Result NVSDK_CONV det_evalc11(ID3D11DeviceContext *ctx, const NVSDK_NGX_Handle *h,
                                        const NVSDK_NGX_Parameter *p, void *cb)
{
    if (t_in_original > 0 || own_call(_ReturnAddress()))
    {
        if (t_in_original == 0) g_n_own.fetch_add(1ull, std::memory_order_relaxed);
        nested_guard ng;
        return reinterpret_cast<pf_eval11>(g_slots[S].tramp[K_EVALC11])(ctx, h, p, cb);
    }
    g_n_eval.fetch_add(1ull, std::memory_order_relaxed);
    g_n_evalc.fetch_add(1ull, std::memory_order_relaxed);
    consider_late_latch(h, p);
    originals_guard og(S, true, g_slots[S].tramp[K_EVALC11]);
    return (NVSDK_NGX_Result)mgpu::calibrator::external_evaluate11((void *)ctx, (const void *)h, (const void *)p, cb);
}

template<int S>
NVSDK_NGX_Result NVSDK_CONV det_release11(NVSDK_NGX_Handle *h)
{
    if (t_in_original > 0 || own_call(_ReturnAddress()))
    {
        if (t_in_original == 0) g_n_own.fetch_add(1ull, std::memory_order_relaxed);
        nested_guard ng;
        return reinterpret_cast<pf_release>(g_slots[S].tramp[K_RELEASE11])(h);
    }
    g_n_release.fetch_add(1ull, std::memory_order_relaxed);
    reg_del((unsigned long long)(uintptr_t)h);
    originals_guard og(S, true, nullptr);
    return (NVSDK_NGX_Result)mgpu::calibrator::external_release11((void *)h);
}

struct det_table_t { void *f[kMaxModules][K_COUNT]; };
template<int S> void fill_det(det_table_t &t)
{
    t.f[S][K_CREATE12] = (void *)&det_create12<S>;
    t.f[S][K_EVAL12] = (void *)&det_eval12<S>;
    t.f[S][K_EVALC12] = (void *)&det_evalc12<S>;
    t.f[S][K_RELEASE12] = (void *)&det_release12<S>;
    t.f[S][K_CREATE11] = (void *)&det_create11<S>;
    t.f[S][K_EVAL11] = (void *)&det_eval11<S>;
    t.f[S][K_EVALC11] = (void *)&det_evalc11<S>;
    t.f[S][K_RELEASE11] = (void *)&det_release11<S>;
    if constexpr (S + 1 < kMaxModules) fill_det<S + 1>(t);
}
const det_table_t &det_table()
{
    static const det_table_t t = [] { det_table_t x{}; fill_det<0>(x); return x; }();
    return t;
}

bool address_patched(void *addr)
{
    for (int i = 0; i < kMaxModules; ++i)
        for (int k = 0; k < K_COUNT; ++k)
            if (g_slots[i].addr[k] == addr && addr != nullptr) return true;
    return false;
}

template<class PF>
bool hook_one(int slot, int kind, void *addr)
{
    if (addr == nullptr || address_patched(addr)) return false;
    auto h = safetyhook::InlineHook::create(addr, det_table().f[slot][kind], safetyhook::InlineHook::StartDisabled);
    if (!h) return false;
    g_slots[slot].h[kind] = std::move(*h);
    g_slots[slot].addr[kind] = addr;
    g_slots[slot].tramp[kind] = (void *)g_slots[slot].h[kind].original<PF>();
    return true;
}

void reset_all_hooks()
{
    for (int i = 0; i < kMaxModules; ++i)
    {
        for (int k = 0; k < K_COUNT; ++k) g_slots[i].h[k].reset();
        for (int k = 0; k < K_COUNT; ++k) { g_slots[i].addr[k] = nullptr; g_slots[i].tramp[k] = nullptr; }
        g_slots[i].installed = false;
    }
}

void refuse(const char *why)
{
    reset_all_hooks();
    g_want.store(false, std::memory_order_release);   // stops the per-present attempts
    char l[620];
    snprintf(l, sizeof l, "[MGPU][R377] NgxHook=1 REFUSED: %s. All NGX modules are as they were. NO NGX ROUTE IS ACTIVE "
             "in this session. The old calibrator installer is removed, so there is no fallback route. "
             "The game's DLSS table, the evaluate-time vector copy and DepthSource=1 are not available until "
             "the inline hook can be installed. Check the SafetyHook build and module/export availability.", why);
    mgpu::diag::error(l);
}
#endif   // MGPU_ALT_HOOKS
}   // namespace

// [ARM 2026-12-06] OUTSIDE the anonymous namespace: fsr2_dlss.cpp links to this one.
void set_own_as_game(bool on) { t_own_as_game = on; }

bool wanted() { return g_want.load(std::memory_order_relaxed); }
// [NGX-TABLE] ngx modules load at multiple times (DLSS enable, RR/FG later);
// keep the periodic scan alive after the first module is live.
bool pending() { return g_want.load(std::memory_order_relaxed); }

void init()
{
    if (!key_is_one()) return;
#if defined(MGPU_ALT_HOOKS)
    static const int anchor = 0;
    HMODULE self = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(&anchor), &self) || self == nullptr)
    {
        mgpu::diag::error("[MGPU][R377] NgxHook=1: the bridge's own image could not be found, so its own NGX calls could "
                          "not be told from the game's. Nothing is installed; no table capture exists in this session.");
        return;
    }
    const unsigned char *base = reinterpret_cast<const unsigned char *>(self);
    const IMAGE_DOS_HEADER *dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(base);
    const IMAGE_NT_HEADERS *nt = reinterpret_cast<const IMAGE_NT_HEADERS *>(base + dos->e_lfanew);
    g_self_lo = reinterpret_cast<uintptr_t>(base);
    g_self_hi = g_self_lo + nt->OptionalHeader.SizeOfImage;
    g_want.store(true, std::memory_order_release);
    mgpu::diag::info("[MGPU][R377] NgxHook=1: the alternative NGX route is ON. Candidate module table: "
                     "nvngx_dlss.dll, nvngx_dlssg.dll, nvngx_dlssd.dll, nvngx.dll, _nvngx.dll; per module hook "
                     "D3D12+D3D11 CreateFeature/EvaluateFeature/ReleaseFeature, plus EvaluateFeature_C if exported. "
                     "The legacy calibrator installer is removed; table capture is always-live and fed only by these "
                     "detours. One scan per second until wanted modules are found; later modules are picked up too.");
    try_install();
#else
    mgpu::diag::warn("[MGPU][R377] NgxHook=1 is in mgpu.ini but THIS BUILD DOES NOT CARRY the inline NGX route "
                     "(SafetyHook was not fetched when the build was configured). The key is ignored; the old "
                     "calibrator installer is removed, so NO NGX table capture exists in this session.");
#endif
}

void try_install()
{
#if defined(MGPU_ALT_HOOKS)
    if (!g_want.load(std::memory_order_relaxed)) return;
    const ULONGLONG now = GetTickCount64();
    unsigned long long prev = g_last_scan_ms.load(std::memory_order_relaxed);
    if (prev != 0ull && now - prev < 1000ull) return;
    if (!g_last_scan_ms.compare_exchange_strong(prev, (unsigned long long)now, std::memory_order_relaxed)) return;
    if (g_busy.exchange(true, std::memory_order_acquire)) return;
    struct unbusy { ~unbusy() { g_busy.store(false, std::memory_order_release); } } ub;

    bool found_any = false;
    for (int s = 0; s < kMaxModules; ++s)
    {
        if (g_slots[s].installed) continue;
        HMODULE hm = GetModuleHandleW(kWNames[s]);
        if (hm == nullptr) continue;
        found_any = true;

        // CreateFeature / EvaluateFeature / EvaluateFeature_C / ReleaseFeature for D3D12 and D3D11.
        void *addr[K_COUNT] = {};
        addr[K_CREATE12] = (void *)GetProcAddress(hm, "NVSDK_NGX_D3D12_CreateFeature");
        addr[K_EVAL12] = (void *)GetProcAddress(hm, "NVSDK_NGX_D3D12_EvaluateFeature");
        addr[K_EVALC12] = (void *)GetProcAddress(hm, "NVSDK_NGX_D3D12_EvaluateFeature_C");
        addr[K_RELEASE12] = (void *)GetProcAddress(hm, "NVSDK_NGX_D3D12_ReleaseFeature");
        addr[K_CREATE11] = (void *)GetProcAddress(hm, "NVSDK_NGX_D3D11_CreateFeature");
        addr[K_EVAL11] = (void *)GetProcAddress(hm, "NVSDK_NGX_D3D11_EvaluateFeature");
        addr[K_EVALC11] = (void *)GetProcAddress(hm, "NVSDK_NGX_D3D11_EvaluateFeature_C");
        addr[K_RELEASE11] = (void *)GetProcAddress(hm, "NVSDK_NGX_D3D11_ReleaseFeature");
        const bool has_eval = addr[K_EVAL12] || addr[K_EVALC12] || addr[K_EVAL11] || addr[K_EVALC11];
        if (!has_eval)
        {
            if (!g_slots[s].missing_said)
            {
                g_slots[s].missing_said = true;
                char l[300];
                snprintf(l, sizeof l, "[MGPU][R377] %s is loaded but exports no supported D3D11/D3D12 NGX EvaluateFeature; skipped.", kNames[s]);
                mgpu::diag::info(l);
            }
            continue;
        }

        bool made = false;
        made |= hook_one<pf_create12>(s, K_CREATE12, addr[K_CREATE12]);
        made |= hook_one<pf_eval12>(s, K_EVAL12, addr[K_EVAL12]);
        made |= hook_one<pf_eval12>(s, K_EVALC12, addr[K_EVALC12]);
        made |= hook_one<pf_release>(s, K_RELEASE12, addr[K_RELEASE12]);
        made |= hook_one<pf_create11>(s, K_CREATE11, addr[K_CREATE11]);
        made |= hook_one<pf_eval11>(s, K_EVAL11, addr[K_EVAL11]);
        made |= hook_one<pf_eval11>(s, K_EVALC11, addr[K_EVALC11]);
        made |= hook_one<pf_release>(s, K_RELEASE11, addr[K_RELEASE11]);

        const bool aliases_only = !made && (address_patched(addr[K_EVAL12]) || address_patched(addr[K_EVALC12]) ||
                                           address_patched(addr[K_EVAL11]) || address_patched(addr[K_EVALC11]));
        if (!made && !aliases_only)
        {
            char l[340];
            snprintf(l, sizeof l, "[MGPU][R377] %s exports NGX EvaluateFeature but SafetyHook could not build any trampoline "
                     "for it; will retry on the next scan.", kNames[s]);
            mgpu::diag::warn(l);
            continue;
        }
        if (!made) { g_slots[s].installed = true; continue; }   // all entry addresses are aliases of an already-hooked slot

        // The calibrator is armed only after the trampolines exist, and before any hook is enabled.
        const bool have_eval_tramp = g_slots[s].tramp[K_EVAL12] || g_slots[s].tramp[K_EVALC12] ||
                                     g_slots[s].tramp[K_EVAL11] || g_slots[s].tramp[K_EVALC11];
        if (!have_eval_tramp)
        {
            char l[340];
            snprintf(l, sizeof l, "[MGPU][R377] %s: optional exports were prepared, but no EvaluateFeature trampoline "
                     "exists yet; the calibrator is not armed and the scan will retry.", kNames[s]);
            mgpu::diag::warn(l);
            continue;
        }
        if (!mgpu::calibrator::arm_external(g_slots[s].tramp[K_CREATE12], g_slots[s].tramp[K_EVAL12], g_slots[s].tramp[K_RELEASE12],
                                            g_slots[s].tramp[K_CREATE11], g_slots[s].tramp[K_EVAL11], g_slots[s].tramp[K_RELEASE11]))
        {
            refuse("no Evaluate trampoline was available for the always-live table capture");
            return;
        }

        bool ok[K_COUNT] = {};
        for (int k = 0; k < K_COUNT; ++k)
        {
            if (!g_slots[s].h[k]) continue;
            ok[k] = g_slots[s].h[k].enable().has_value();
            if (!ok[k])
            {
                char wl[300];
                snprintf(wl, sizeof wl, "[MGPU][R377] %s: an NGX export hook could not be enabled; continuing with the rest.", kNames[s]);
                mgpu::diag::warn(wl);
            }
        }
        const bool live_e = ok[K_EVAL12] || ok[K_EVALC12] || ok[K_EVAL11] || ok[K_EVALC11];
        if (!live_e)
        {
            char wl[320];
            snprintf(wl, sizeof wl, "[MGPU][R377] %s: no EvaluateFeature entry could be enabled; this module is not live.", kNames[s]);
            mgpu::diag::error(wl);
            continue;
        }
        g_slots[s].installed = true;
        g_live.store(true, std::memory_order_release);
        char l[760];
        snprintf(l, sizeof l,
                 "[MGPU][R377] HOOK LIVE on %s %p: D3D12 Create=%s Evaluate=%s EvalC=%s Release=%s | D3D11 Create=%s Evaluate=%s EvalC=%s Release=%s. "
                 "Calls from other modules reach the calibrator through that module's own trampolines; the bridge's own calls "
                 "(image %p-%p) go straight to the real functions. No import slot and no data word of any module was written. Method: N01950.",
                 kNames[s], (void *)hm,
                 ok[K_CREATE12] ? "YES" : "no", ok[K_EVAL12] ? "YES" : "no", ok[K_EVALC12] ? "YES" : "no", ok[K_RELEASE12] ? "YES" : "no",
                 ok[K_CREATE11] ? "YES" : "no", ok[K_EVAL11] ? "YES" : "no", ok[K_EVALC11] ? "YES" : "no", ok[K_RELEASE11] ? "YES" : "no",
                 (void *)g_self_lo, (void *)g_self_hi);
        mgpu::diag::info(l);
    }

    if (!found_any && g_tries.fetch_add(1, std::memory_order_relaxed) == 0)
        mgpu::diag::info("[MGPU][R377] no candidate NGX module loaded yet (nvngx_dlss/dlssg/dlssd/nvngx/_nvngx.dll). "
                         "Checked once per second; this is normal before the game creates its DLSS device.");
#endif
}

void uninstall()
{
#if defined(MGPU_ALT_HOOKS)
    if (!g_want.load(std::memory_order_relaxed) && !g_live.load(std::memory_order_relaxed)) return;
    g_want.store(false, std::memory_order_release);
    reset_all_hooks();
    char l[600];
    snprintf(l, sizeof l, "[MGPU][R377] hook removed. Totals: game creates %llu, evaluates %llu (D3D12=%llu D3D11=%llu _C=%llu), "
             "releases %llu | the bridge's own calls passed straight through %llu | late latches %llu.",
             g_n_create.load(std::memory_order_relaxed), g_n_eval.load(std::memory_order_relaxed),
             g_n_eval12.load(std::memory_order_relaxed), g_n_eval11.load(std::memory_order_relaxed),
             g_n_evalc.load(std::memory_order_relaxed), g_n_release.load(std::memory_order_relaxed),
             g_n_own.load(std::memory_order_relaxed), g_n_late_latch.load(std::memory_order_relaxed));
    mgpu::diag::info(l);
    g_live.store(false, std::memory_order_release);
#endif
}
}   // namespace altngx
}   // namespace mgpu
