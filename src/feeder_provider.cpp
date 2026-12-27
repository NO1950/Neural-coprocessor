// MGPU Bridge - [FEEDER 2026-12-24] synthetic guide provider, DX11 first slice.
#include <windows.h>
#include <d3d11.h>
#include <d3d12.h>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include <reshade.hpp>

#include "feeder_provider.hpp"
#include "feeder_observe.hpp"
#include "calibrator.hpp"
#include "contract_owner.hpp"
#include "gpu1_context.hpp"
#include "depth_src.hpp"
#include "diag.hpp"

namespace mgpu::feeder
{
namespace
{
std::atomic<int> g_cfg{ -1 };          // -1 unknown, 0 off, 1 Feeder=1
std::atomic<int> g_active_logged{ 0 };

// The validated per-frame D3D11 guide sources.  Written and read only on the
// game's render thread (dllmain finish_effects -> dx11_producer finish_effects
// on that same call).  The producer's D3D12 list reads the shared carriers,
// not these raw D3D11 pointers.
void *g_depth11 = nullptr;
void *g_mvec11 = nullptr;
unsigned g_w = 0, g_h = 0;
bool g_valid = false;
std::atomic<unsigned> g_depth_inverted{ 1 };

// The owner instance is the provider generation.  A D3D12 carrier remake
// (size/format) bumps it in publish_dx11_carriers; a changed validated D3D11
// guide pair bumps it in prepare_d3d11 (ReShade reload/provider rebuild).
// Either way the next accepted publication has a new owner_instance, so the
// ledger turns it into the existing EPOCH LOST, not a silent mid-epoch switch.
unsigned long long g_generation = 1ull;
unsigned long long g_last_depth12 = 0ull, g_last_mvec12 = 0ull;
unsigned long long g_last_depth11 = 0ull, g_last_mvec11 = 0ull;
bool g_first_publish = true;
std::atomic<bool> g_reset_pending{true};
bool g_gate_said = false;
std::atomic<bool> g_native_seen{false};
std::atomic<bool> g_native_said{false};
bool g_publish_refused_said = false;
unsigned long long g_published = 0ull;
unsigned long long g_refused = 0ull;
unsigned long long g_prepared = 0ull;
unsigned g_last_missing = 0u;          // bit mask: 1 MV missing, 2 Depth missing, 4 bad desc, 8 bad backbuffer
bool g_missing_said = false;

// [FEEDER-DX12 2026-12-27] Same logical provider (SRC_FEEDER=8), second API
// backend.  These are native game-device outputs, not D3D11 producer carriers;
// keeping the state separate avoids mixing the two acquisition paths.
void *g_dx12_depth = nullptr;
void *g_dx12_mvec = nullptr;
bool g_dx12_valid = false;
unsigned long long g_dx12_generation = 1ull;
unsigned long long g_dx12_last_depth = 0ull, g_dx12_last_mvec = 0ull;
unsigned long long g_dx12_prepared = 0ull, g_dx12_published = 0ull;
std::atomic<bool> g_dx12_reset_pending{true};
bool g_dx12_first_publish = true;
std::atomic<unsigned long long> g_seen_reset_serial{0ull};
// One render-thread preparation is held back after an explicit reset.  That
// gives a still-active native publisher one full evaluate/finish-effects frame
// to publish its new-epoch table before Feeder may bind; a TAA arm loses only
// that one frame and binds on the next.
std::atomic<bool> g_settle_native_first{false};

bool read_cfg()
{
    int c = g_cfg.load(std::memory_order_relaxed);
    if (c < 0)
    {
        // The panel's ui_ini_read() is a process mirror and does not see an
        // external edit.  Route selection is re-read at each explicit arm, so
        // use the whole-file reader here (ui_ini_read_word), not the mirror.
        char fv[24] = {};
        mgpu::gpu1::ui_ini_read_word("Feeder", fv, sizeof fv);
        c = (atoi(fv) == 1) ? 1 : 0;
        g_cfg.store(c, std::memory_order_relaxed);
    }
    return c == 1;
}

// [END-UNIFY 2026-12-27] Feeder admission is scoped to the current explicit
// arm, not the whole process.  reset_contract_epoch() advances the calibrator
// token on the bridge thread; this render-thread function consumes it before
// active()/prepare*.  g_cfg is invalidated so an external Feeder=0/1 edit is
// picked up at the same boundary.  The owner ledger has already cleared its
// own lost_src in reset_epoch(); this drops only Feeder's local veto/log cache.
void sync_arm_scope()
{
    const unsigned long long serial = mgpu::calibrator::contract_reset_serial();
    unsigned long long seen = g_seen_reset_serial.load(std::memory_order_acquire);
    if (serial == seen) return;
    if (!g_seen_reset_serial.compare_exchange_strong(seen, serial, std::memory_order_acq_rel)) return;
    g_cfg.store(-1, std::memory_order_relaxed);
    g_native_seen.store(false, std::memory_order_release);
    g_native_said.store(false, std::memory_order_relaxed);
    g_publish_refused_said = false;
    g_first_publish = true;
    g_dx12_first_publish = true;
    g_reset_pending.store(true, std::memory_order_release);
    g_dx12_reset_pending.store(true, std::memory_order_release);
    g_settle_native_first.store(true, std::memory_order_release);
    char l[300];
    snprintf(l, sizeof l,
             "[MGPU][FEEDER] fresh-arm scope serial=%llu: native-owner veto reset; this arm uses "
             "native when it has a declaration, otherwise Feeder may bind. Feeder setting is re-read now.",
             serial);
    mgpu::diag::info(l);
}

void log_active_once()
{
    if (g_active_logged.exchange(1) != 0) return;
    mgpu::diag::info("[MGPU][FEEDER] Feeder=1 + strict declared-depth route: synthetic guide provider ON "
                     "(src=8 evidence=1). Feeder-style built-in optical flow + ReShade generic depth -> "
                     "DLSS5_MV(RG16F) + DLSS5_Depth(R32F). No NGX/DLAA/consumer/backbuffer write in this slice.");
}

bool is_native_owner_or_contract()
{
    mgpu::contract::owner_epoch o{};
    mgpu::calibrator::contract_owner_read(o);
    if (o.state == mgpu::contract::owner_state::bound && o.src != mgpu::contract::SRC_FEEDER)
        return true;
    // A Feeder-first bind loses THIS epoch when a native publisher arrives.
    // The rejected publisher is recorded in the ledger and the next render
    // call latches the veto for the rest of this arm.  The next explicit End
    // ON is a new provider-selection scope (reset_epoch clears lost_src and
    // advances reset_serial), so TAA can fall back to Feeder without restart.
    if (o.lost_src >= mgpu::contract::SRC_NGX && o.lost_src <= mgpu::contract::SRC_RE_SCENE)
        return true;
    mgpu::calibrator::table t{};
    if (mgpu::calibrator::read(t) && t.evidence == 1u && t.src >= 1u && t.src <= 5u)
        return true;
    return false;
}

void clear_frame_handles()
{
    g_depth11 = nullptr;
    g_mvec11 = nullptr;
    g_w = g_h = 0;
    g_valid = false;
}

void refused_reason(unsigned mask)
{
    if (mask == 0 || (g_missing_said && mask == g_last_missing)) return;
    g_missing_said = true;
    g_last_missing = mask;
    char l[520];
    snprintf(l, sizeof l,
             "[MGPU][FEEDER] guide gate: %s%s%s%s%s - no table published this frame (whole pair withheld).",
             (mask & 1u) ? "DLSS5_MV missing; " : "", (mask & 2u) ? "DLSS5_Depth missing; " : "",
             (mask & 4u) ? "unexpected MV/Depth description; " : "",
             (mask & 8u) ? "guide extent != backbuffer; " : "",
             (mask & 16u) ? "DLSS5_Feed technique missing or disabled; " : "");
    mgpu::diag::warn(l);
}

bool desc_matches(ID3D11Texture2D *t, unsigned w, unsigned h, DXGI_FORMAT fmt)
{
    if (t == nullptr) return false;
    D3D11_TEXTURE2D_DESC d{};
    t->GetDesc(&d);
    return d.Width == w && d.Height == h && d.SampleDesc.Count == 1u && d.Format == fmt;
}

}   // namespace

bool enabled()
{
    return read_cfg();
}

bool active()
{
    sync_arm_scope();
    if (!read_cfg()) return false;
    const bool strict = mgpu::depthsrc::wants_dlss() || mgpu::depthsrc::wants_fsr();
    if (!strict)
    {
        if (!g_gate_said)
        {
            g_gate_said = true;
            mgpu::diag::warn("[MGPU][FEEDER] Feeder=1 is set but the strict declared-depth route is OFF "
                             "(DepthContract=1 or DepthSource=1/4 is required). The provider stays inactive; "
                             "the old legacy/tap path is untouched.");
        }
        return false;
    }
    log_active_once();
    return true;
}

// [FEEDER-UNIFY 2026-12-27] One lifecycle for the guide shader and the guide
// provider.  The preset only has to load DLSS5_Feed.fx; whether its 84 passes
// actually run is decided here from the same state that decides Feeder's
// publication: Feeder=1, an arm window (requested/armed, not draining or
// finished), and no native owner/contract.  Native wins -> OFF; bridge OFF or
// unarmed -> OFF; Feeder=0 -> OFF.  The effect is ON only while Feeder can
// really be the guide source, so an always-listed Feed preset no longer makes
// native titles pay optical flow on GPU 0.
void reconcile_technique(void *effect_runtime)
{
    auto *rt = static_cast<reshade::api::effect_runtime *>(effect_runtime);
    if (rt == nullptr) return;
    const reshade::api::effect_technique tech =
        rt->find_technique("DLSS5_Feed.fx", "DLSS5_Feed");
    if (tech.handle == 0) return;

    const bool cfg = enabled();
    const bool native = is_native_owner_or_contract();
    const bool arm_window = mgpu::gpu1::stream_arm_active_for_feeder();
    const bool want = cfg && arm_window && !native;
    const bool cur = rt->get_technique_state(tech);
    if (cur == want) return;

    rt->set_technique_state(tech, want);
    char l[340];
    snprintf(l, sizeof l,
             "[MGPU][FEEDER] DLSS5_Feed technique auto-%s: Feeder=%d, arm_window=%d, native_owner=%d. "
             "Feeder owns the guide shader; the single feed preset only loads it.",
             want ? "ON" : "OFF", cfg ? 1 : 0, arm_window ? 1 : 0, native ? 1 : 0);
    mgpu::diag::info(l);
}

void *dx11_depth_texture() { return g_valid ? g_depth11 : nullptr; }
void *dx11_mvec_texture()  { return g_valid ? g_mvec11 : nullptr; }
bool dx11_valid()          { return g_valid; }

bool prepare_d3d11(void *effect_runtime, unsigned backbuffer_w, unsigned backbuffer_h,
                   unsigned backbuffer_fmt)
{
    (void)backbuffer_fmt;
    clear_frame_handles();
    if (!active())
    {
        return false;
    }
    auto *rt = static_cast<reshade::api::effect_runtime *>(effect_runtime);
    if (rt == nullptr) return false;
    reshade::api::device *dev = rt->get_device();
    if (dev == nullptr || dev->get_api() != reshade::api::device_api::d3d11) return false;
    // [FEEDER-UNIFY 2026-12-27] reconcile_technique() keeps DLSS5_Feed OFF
    // outside the arm window and whenever a native owner wins.  Do not report
    // that intentional state as a guide gate refusal.
    if (is_native_owner_or_contract() || !mgpu::gpu1::stream_arm_active_for_feeder())
        return false;
    if (g_settle_native_first.exchange(false, std::memory_order_acq_rel)) return false;

    // ReShade's effect_texture_variable is only valid until the next effect
    // reload.  Resolve it on every frame instead of caching a stale handle
    // across a reload/runtime rebuild; the lookup is two small table probes
    // beside the bindings already fetched here.
    const reshade::api::effect_texture_variable mv_var =
        rt->find_texture_variable(nullptr, "DLSS5_MV");
    const reshade::api::effect_texture_variable d_var =
        rt->find_texture_variable(nullptr, "DLSS5_Depth");
    if (mv_var.handle == 0 || d_var.handle == 0)
    {
        refused_reason((mv_var.handle == 0 ? 1u : 0u) | (d_var.handle == 0 ? 2u : 0u));
        return false;
    }
    // The MVP is the built-in estimator only (DLSS5_MV_PROVIDER=5). If the user
    // forgot the preprocessor definition the shader defaults to 0
    // (texMotionVectors): publishing that silently would be a zero/foreign
    // vector field. Refuse with a named reason instead. Per-effect definition
    // first, then the global list, exactly like Feeder's ReadMvProviderMode().
    {
        static bool provider_said = false;
        char mvdef[16] = {};
        int mode = 0;
        if (rt->get_preprocessor_definition_for_effect("DLSS5_Feed.fx", "DLSS5_MV_PROVIDER", mvdef) ||
            rt->get_preprocessor_definition("DLSS5_MV_PROVIDER", mvdef))
            mode = atoi(mvdef);
        if (mode != 5)
        {
            if (!provider_said)
            {
                provider_said = true;
                char ml[280];
                snprintf(ml, sizeof ml,
                         "[MGPU][FEEDER] DLSS5_MV_PROVIDER is %d, not 5 (Feeder's built-in estimator). "
                         "No guide table is published until the effect is compiled with DLSS5_MV_PROVIDER=5.",
                         mode);
                mgpu::diag::warn(ml);
            }
            return false;
        }
    }

    // A bound texture is not proof that the guide shader ran this frame.  A
    // disabled/recompiling/missing technique can leave last frame's MV and
    // depth bindings in place.  Refuse that pair instead of publishing stale
    // guide content as current.  This is the cheap CPU-side companion to the
    // existing GPU content probes; it does not claim the passes executed.
    {
        const reshade::api::effect_technique tech =
            rt->find_technique("DLSS5_Feed.fx", "DLSS5_Feed");
        if (tech.handle == 0 || !rt->get_technique_state(tech))
        {
            refused_reason(16u);
            return false;
        }
    }

    reshade::api::resource_view mv_srv{}, mv_srgb{}, d_srv{}, d_srgb{};
    rt->get_texture_binding(mv_var, &mv_srv, &mv_srgb);
    rt->get_texture_binding(d_var, &d_srv, &d_srgb);
    if (mv_srv.handle == 0 || d_srv.handle == 0)
    {
        refused_reason((mv_srv.handle == 0 ? 1u : 0u) | (d_srv.handle == 0 ? 2u : 0u));
        return false;
    }

    void *mv_raw = reinterpret_cast<void *>(dev->get_resource_from_view(mv_srv).handle);
    void *d_raw  = reinterpret_cast<void *>(dev->get_resource_from_view(d_srv).handle);
    auto *mv_tex = reinterpret_cast<ID3D11Texture2D *>(mv_raw);
    auto *d_tex  = reinterpret_cast<ID3D11Texture2D *>(d_raw);
    if (!desc_matches(mv_tex, backbuffer_w, backbuffer_h, DXGI_FORMAT_R16G16_FLOAT) ||
        !desc_matches(d_tex, backbuffer_w, backbuffer_h, DXGI_FORMAT_R32_FLOAT))
    {
        refused_reason(4u);
        return false;
    }

    // What ReShade's depth macro says about the RAW values DLSS5_Feed.fx emits.
    // Feeder itself reads the per-effect definition first, then the global one;
    // default is ReShade.fxh's own true when the definition is absent.
    char v[16] = {};
    bool rev = true;
    if (rt->get_preprocessor_definition_for_effect("DLSS5_Feed.fx", "RESHADE_DEPTH_INPUT_IS_REVERSED", v) ||
        rt->get_preprocessor_definition("RESHADE_DEPTH_INPUT_IS_REVERSED", v))
        rev = atoi(v) != 0;
    g_depth_inverted.store(rev ? 1u : 0u, std::memory_order_relaxed);

    // [FEEDER 2026-12-24] A ReShade reload / guide texture replacement is a
    // provider rebuild too.  The old generation only followed the D3D12
    // carriers, so a replaced D3D11 pair kept the same owner_instance and
    // slipped through as the same declaration.  Bump once when either
    // validated source handle changes; the next accepted publication will
    // then become the existing instance-change/EPOCH LOST rule.
    const unsigned long long d11 = (unsigned long long)(uintptr_t)d_raw;
    const unsigned long long m11 = (unsigned long long)(uintptr_t)mv_raw;
    if ((g_last_depth11 != 0ull || g_last_mvec11 != 0ull) &&
        (d11 != g_last_depth11 || m11 != g_last_mvec11))
    {
        ++g_generation;
    g_reset_pending.store(true, std::memory_order_release);
        char gl[360];
        snprintf(gl, sizeof gl,
                 "[MGPU][FEEDER] guide generation %llu: DLSS5_Depth 0x%llx -> 0x%llx | "
                 "DLSS5_MV 0x%llx -> 0x%llx. A reloaded/rebuilt provider is a new owner_instance; "
                 "the ledger will require a new epoch (never a silent switch).",
                 g_generation, g_last_depth11, d11, g_last_mvec11, m11);
        mgpu::diag::info(gl);
    }
    g_last_depth11 = d11;
    g_last_mvec11 = m11;

    g_depth11 = d_raw;
    g_mvec11 = mv_raw;
    g_w = backbuffer_w;
    g_h = backbuffer_h;
    g_valid = true;
    ++g_prepared;
    // Opt-in, read-only 1x1 observation.  With FeederObserve absent/0 this is
    // one cached atomic load and no allocation, copy, map or log.
    mgpu::feeder::observe::on_frame(effect_runtime, g_prepared);
    if (g_prepared == 1ull || (g_prepared % 600ull) == 0ull)
    {
        char l[520];
        snprintf(l, sizeof l,
                 "[MGPU][FEEDER] guides READY n=%llu: DLSS5_MV=0x%llx RG16F %ux%u | DLSS5_Depth=0x%llx R32F %ux%u | "
                 "depth_inverted=%d | backbuffer=%ux%u fmt=%u. No NGX/DLAA: these are guide textures only.",
                 g_prepared, (unsigned long long)(uintptr_t)mv_raw, backbuffer_w, backbuffer_h,
                 (unsigned long long)(uintptr_t)d_raw, backbuffer_w, backbuffer_h, rev ? 1 : 0,
                 backbuffer_w, backbuffer_h, backbuffer_fmt);
        mgpu::diag::info(l);
    }
    return true;
}

// [FEEDER-DX12 2026-12-27] Same SRC_FEEDER=8 provider, native D3D12 backend.
bool prepare_d3d12(void *effect_runtime, void *command_list, unsigned long long color_handle,
                   unsigned backbuffer_w, unsigned backbuffer_h, unsigned backbuffer_fmt)
{
    g_dx12_depth = nullptr;
    g_dx12_mvec = nullptr;
    g_dx12_valid = false;
    if (!active() || command_list == nullptr || color_handle == 0ull ||
        backbuffer_w == 0u || backbuffer_h == 0u) return false;

    auto *rt = static_cast<reshade::api::effect_runtime *>(effect_runtime);
    if (rt == nullptr) return false;
    reshade::api::device *dev = rt->get_device();
    if (dev == nullptr || dev->get_api() != reshade::api::device_api::d3d12) return false;
    // [FEEDER-UNIFY 2026-12-27] Same rule as the D3D11 backend: OFF/unarmed or
    // a native owner means Feeder is not the provider; not a gate failure.
    if (is_native_owner_or_contract() || !mgpu::gpu1::stream_arm_active_for_feeder())
        return false;
    if (g_settle_native_first.exchange(false, std::memory_order_acq_rel)) return false;

    {
        static bool provider_said12 = false;
        char mvdef[16] = {};
        int mode = 0;
        if (rt->get_preprocessor_definition_for_effect("DLSS5_Feed.fx", "DLSS5_MV_PROVIDER", mvdef) ||
            rt->get_preprocessor_definition("DLSS5_MV_PROVIDER", mvdef))
            mode = atoi(mvdef);
        if (mode != 5)
        {
            if (!provider_said12)
            {
                provider_said12 = true;
                char ml[320];
                snprintf(ml, sizeof ml,
                         "[MGPU][FEEDER][DX12] DLSS5_MV_PROVIDER is %d, not 5 (Feeder's built-in estimator). "
                         "No guide table is published until the effect is compiled with DLSS5_MV_PROVIDER=5.", mode);
                mgpu::diag::warn(ml);
            }
            return false;
        }
    }

    {
        const reshade::api::effect_technique tech = rt->find_technique("DLSS5_Feed.fx", "DLSS5_Feed");
        if (tech.handle == 0 || !rt->get_technique_state(tech))
        {
            refused_reason(16u);
            return false;
        }
    }

    const reshade::api::effect_texture_variable mv_var = rt->find_texture_variable("DLSS5_Feed.fx", "DLSS5_MV");
    const reshade::api::effect_texture_variable d_var = rt->find_texture_variable("DLSS5_Feed.fx", "DLSS5_Depth");
    refused_reason((mv_var.handle == 0 ? 1u : 0u) | (d_var.handle == 0 ? 2u : 0u));
    if (mv_var.handle == 0 || d_var.handle == 0) return false;

    reshade::api::resource_view mv_srv{}, mv_srgb{}, d_srv{}, d_srgb{};
    rt->get_texture_binding(mv_var, &mv_srv, &mv_srgb);
    rt->get_texture_binding(d_var, &d_srv, &d_srgb);
    if (mv_srv.handle == 0 || d_srv.handle == 0)
    {
        refused_reason((mv_srv.handle == 0 ? 1u : 0u) | (d_srv.handle == 0 ? 2u : 0u));
        return false;
    }

    auto *mv_res = reinterpret_cast<ID3D12Resource *>(
        static_cast<uintptr_t>(dev->get_resource_from_view(mv_srv).handle));
    auto *d_res = reinterpret_cast<ID3D12Resource *>(
        static_cast<uintptr_t>(dev->get_resource_from_view(d_srv).handle));
    if (mv_res == nullptr || d_res == nullptr) { refused_reason(4u); return false; }
    const D3D12_RESOURCE_DESC md = mv_res->GetDesc();
    const D3D12_RESOURCE_DESC dd = d_res->GetDesc();
    const bool md_ok = md.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE2D &&
                       md.Width == backbuffer_w && md.Height == backbuffer_h &&
                       md.Format == DXGI_FORMAT_R16G16_FLOAT && md.SampleDesc.Count == 1u;
    const bool dd_ok = dd.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE2D &&
                       dd.Width == backbuffer_w && dd.Height == backbuffer_h &&
                       dd.Format == DXGI_FORMAT_R32_FLOAT && dd.SampleDesc.Count == 1u;
    if (!md_ok || !dd_ok) { refused_reason(4u); return false; }

    char v[16] = {};
    bool rev = true;
    if (rt->get_preprocessor_definition_for_effect("DLSS5_Feed.fx", "RESHADE_DEPTH_INPUT_IS_REVERSED", v) ||
        rt->get_preprocessor_definition("RESHADE_DEPTH_INPUT_IS_REVERSED", v))
        rev = atoi(v) != 0;
    g_depth_inverted.store(rev ? 1u : 0u, std::memory_order_relaxed);

    if (is_native_owner_or_contract()) g_native_seen.store(true, std::memory_order_release);
    if (g_native_seen.load(std::memory_order_acquire))
    {
        if (!g_native_said.exchange(true, std::memory_order_acq_rel))
        {
            mgpu::diag::info("[MGPU][FEEDER][DX12] a native guide owner / contract has been seen in this process; "
                             "SRC_FEEDER does not bind or publish (yield before the ledger).");
        }
        return false;
    }

    mgpu::contract::owner_epoch o{};
    mgpu::calibrator::contract_owner_read(o);
    if (o.state == mgpu::contract::owner_state::lost ||
        o.state == mgpu::contract::owner_state::no_contract)
        return false;
    if (o.state == mgpu::contract::owner_state::bound && o.src != mgpu::contract::SRC_FEEDER)
    {
        g_native_seen.store(true, std::memory_order_release);
        return false;
    }

    const unsigned long long d12 = (unsigned long long)(uintptr_t)d_res;
    const unsigned long long m12 = (unsigned long long)(uintptr_t)mv_res;
    const unsigned long long prev_d12 = g_dx12_last_depth;
    const unsigned long long prev_m12 = g_dx12_last_mvec;
    if (d12 != prev_d12 || m12 != prev_m12)
    {
        if (prev_d12 != 0ull || prev_m12 != 0ull) ++g_dx12_generation;
        g_dx12_last_depth = d12;
        g_dx12_last_mvec = m12;
        g_dx12_reset_pending.store(true, std::memory_order_release);
        char gl[360];
        snprintf(gl, sizeof gl,
                 "[MGPU][FEEDER][DX12] guide generation %llu: native DLSS5_Depth=0x%llx -> 0x%llx | "
                 "DLSS5_MV=0x%llx -> 0x%llx. A reloaded/rebuilt effect is a new owner_instance; "
                 "the ledger requires a new epoch, never a silent switch.",
                 g_dx12_generation, prev_d12, d12, prev_m12, m12);
        mgpu::diag::info(gl);
    }

    mgpu::calibrator::table t{};
    t.color = color_handle;
    t.depth = d12;
    t.mvec = m12;
    t.mv_scale_x = 1.0f;
    t.mv_scale_y = 1.0f;
    t.jitter_x = 0.0f;
    t.jitter_y = 0.0f;
    t.depth_inverted = g_depth_inverted.load(std::memory_order_relaxed) ? 1u : 0u;
    t.mv_low_res = 1u;
    t.mv_jittered = 0u;
    t.is_hdr = 0u;
    t.auto_exposure = 0u;
    t.create_flags = (t.mv_low_res ? 2u : 0u) | (t.depth_inverted ? 8u : 0u);
    t.reset = g_dx12_reset_pending.load(std::memory_order_acquire) ? 1u : 0u;
    t.render_w = backbuffer_w; t.render_h = backbuffer_h;
    t.display_w = backbuffer_w; t.display_h = backbuffer_h;
    t.sub_w = backbuffer_w; t.sub_h = backbuffer_h;
    t.owner_instance = g_dx12_generation;
    t.evidence = 1u;
    t.have = mgpu::calibrator::KEY_COLOR | mgpu::calibrator::KEY_DEPTH | mgpu::calibrator::KEY_MVEC |
             mgpu::calibrator::KEY_MV_SCALE | mgpu::calibrator::KEY_JITTER |
             mgpu::calibrator::KEY_RESET | mgpu::calibrator::KEY_FLAGS |
             mgpu::calibrator::KEY_RENDER_EXT | mgpu::calibrator::KEY_DISPLAY_EXT |
             mgpu::calibrator::KEY_SUBRECTS;

    unsigned long long commit = 0ull;
    const bool ok = mgpu::calibrator::publish_external(t, mgpu::contract::SRC_FEEDER, &commit);
    if (!ok)
    {
        ++g_refused;
        if (!g_publish_refused_said)
        {
            g_publish_refused_said = true;
            mgpu::diag::warn("[MGPU][FEEDER][DX12] publish_external refused the src=8 table (owner/epoch rule). "
                             "No fallback/source switch; the epoch ledger decides.");
        }
        return false;
    }

    ++g_dx12_published;
    g_dx12_depth = d_res;
    g_dx12_mvec = mv_res;
    g_dx12_valid = true;
    ++g_dx12_prepared;
    g_dx12_reset_pending.store(false, std::memory_order_release);

    // The same two helpers the A3 external provider uses, on ReShade's own
    // submitted finish-effects list.  ReShade effect outputs are in
    // ALL_SHADER_RESOURCE (0xC0) here; each helper transitions to COPY_SOURCE
    // and restores 0xC0 around its copy.  No new queue, fence or carrier.
    mgpu::depthsrc::on_declared_external(command_list, d12, 0xC0u, backbuffer_w, backbuffer_h);
    mgpu::gpu1::stream_mvec_copy_declared(command_list, m12, 0xC0u);

    if (g_dx12_first_publish || (g_dx12_published % 600ull) == 0ull)
    {
        g_dx12_first_publish = false;
        char l[660];
        snprintf(l, sizeof l,
                 "[MGPU][FEEDER][DX12] PUBLISHED src=8 evidence=1 gen=%llu commit=%llu | color=0x%llx depth=0x%llx mvec=0x%llx %ux%u "
                 "fmt=%u | scale=1.0 jitter=0 reset=%u depth_inverted=%u mv_low_res=1 | published=%llu refused=%llu. "
                 "Native D3D12 effect textures; existing owner/transport route. No D3D11 producer, no carrier copy.",
                 g_dx12_generation, commit, color_handle, d12, m12, backbuffer_w, backbuffer_h, backbuffer_fmt,
                 t.reset, t.depth_inverted, g_dx12_published, g_refused);
        mgpu::diag::info(l);
    }
    return true;
}

void *dx12_depth_texture() { return g_dx12_valid ? g_dx12_depth : nullptr; }
void *dx12_mvec_texture()  { return g_dx12_valid ? g_dx12_mvec : nullptr; }
bool dx12_valid()          { return g_dx12_valid; }

bool publish_dx11_carriers(void *color_carrier12, void *depth_carrier12,
                           void *mvec_carrier12, unsigned width, unsigned height)
{
    if (!active()) return false;
    if (color_carrier12 == nullptr || depth_carrier12 == nullptr ||
        mvec_carrier12 == nullptr || width == 0u || height == 0u)
        return false;

    if (is_native_owner_or_contract()) g_native_seen.store(true, std::memory_order_release);
    if (g_native_seen.load(std::memory_order_acquire))
    {
        if (!g_native_said.exchange(true, std::memory_order_acq_rel))
        {
            mgpu::diag::info("[MGPU][FEEDER] a native guide owner / contract has been seen in this process; "
                             "SRC_FEEDER does not bind or publish (yield before the ledger).");
        }
        return false;
    }

    mgpu::contract::owner_epoch o{};
    mgpu::calibrator::contract_owner_read(o);
    if (o.state == mgpu::contract::owner_state::lost ||
        o.state == mgpu::contract::owner_state::no_contract)
        return false;
    if (o.state == mgpu::contract::owner_state::bound && o.src != mgpu::contract::SRC_FEEDER)
    {
        g_native_seen.store(true, std::memory_order_release);
        return false;
    }

    const unsigned long long d12 = (unsigned long long)(uintptr_t)depth_carrier12;
    const unsigned long long m12 = (unsigned long long)(uintptr_t)mvec_carrier12;
    if (d12 != g_last_depth12 || m12 != g_last_mvec12)
    {
        if (g_last_depth12 != 0ull || g_last_mvec12 != 0ull) ++g_generation;
        g_last_depth12 = d12;
        g_last_mvec12 = m12;
        g_reset_pending.store(true, std::memory_order_release);
        char gl[300];
        snprintf(gl, sizeof gl,
                 "[MGPU][FEEDER] carrier generation %llu: depth12=0x%llx mvec12=0x%llx %ux%u. "
                 "owner_instance changes; a material remake therefore becomes EPOCH LOST, never a silent switch.",
                 g_generation, d12, m12, width, height);
        mgpu::diag::info(gl);
    }

    mgpu::calibrator::table t{};
    t.color = (unsigned long long)(uintptr_t)color_carrier12;
    t.depth = d12;
    t.mvec = m12;
    t.mv_scale_x = 1.0f;
    t.mv_scale_y = 1.0f;
    t.jitter_x = 0.0f;
    t.jitter_y = 0.0f;
    t.depth_inverted = g_depth_inverted.load(std::memory_order_relaxed) ? 1u : 0u;
    t.mv_low_res = 1u;                 // Feeder's MV grid is the synthetic render extent (= backbuffer here)
    t.mv_jittered = 0u;
    t.is_hdr = 0u;
    t.auto_exposure = 0u;
    t.create_flags = (t.mv_low_res ? 2u : 0u) | (t.depth_inverted ? 8u : 0u);
    t.reset = g_reset_pending.load(std::memory_order_acquire) ? 1u : 0u;
    t.render_w = width; t.render_h = height;
    t.display_w = width; t.display_h = height;
    t.sub_w = width; t.sub_h = height;
    t.owner_instance = g_generation;
    t.evidence = 1u;
    t.have = mgpu::calibrator::KEY_COLOR | mgpu::calibrator::KEY_DEPTH | mgpu::calibrator::KEY_MVEC |
             mgpu::calibrator::KEY_MV_SCALE | mgpu::calibrator::KEY_JITTER |
             mgpu::calibrator::KEY_RESET | mgpu::calibrator::KEY_FLAGS |
             mgpu::calibrator::KEY_RENDER_EXT | mgpu::calibrator::KEY_DISPLAY_EXT |
             mgpu::calibrator::KEY_SUBRECTS;

    unsigned long long commit = 0ull;
    const bool ok = mgpu::calibrator::publish_external(t, mgpu::contract::SRC_FEEDER, &commit);
    if (ok)
    {
        ++g_published;
        g_reset_pending.store(false, std::memory_order_release);
        if (g_first_publish || (g_published % 600ull) == 0ull)
        {
            g_first_publish = false;
            char l[620];
            snprintf(l, sizeof l,
                     "[MGPU][FEEDER] PUBLISHED src=8 evidence=1 gen=%llu commit=%llu | color=0x%llx depth=0x%llx mvec=0x%llx %ux%u "
                     "| scale=1.0 jitter=0 reset=%u depth_inverted=%u mv_low_res=1 | published=%llu refused=%llu. "
                     "The guide pair is in calibrator::table; existing owner ledger decides binding.",
                     g_generation, commit, t.color, d12, m12, width, height, t.reset, t.depth_inverted,
                     g_published, g_refused);
            mgpu::diag::info(l);
        }
        return true;
    }
    ++g_refused;
    if (!g_publish_refused_said)
    {
        g_publish_refused_said = true;
        mgpu::diag::warn("[MGPU][FEEDER] publish_external refused the src=8 table (owner/epoch rule or "
                         "depth adapter off). No fallback/source switch; the epoch ledger decides.");
    }
    return false;
}

}   // namespace mgpu::feeder
