// MGPU Bridge - the RE Engine provider's contract adapter (2026-12-06). See re_provider.h.
//
// This is the fifth provider (src=5), a peer of NGX(1)/FFX(2)/FSR2 pass-hash(3)/legacy FSR2(4):
// it writes the SAME `calibrator::table` through the SAME `publish_external`, so the existing
// transport (MVec/Depth), NR and FG read it exactly as they read the other providers. No new path.
//
// The A3 module (REFramework core, headless) calls this export; the handles are ID3D12Resource* in
// the same process. The depth declaration is the FSR2-chain pattern (depthsrc::on_declared) with
// the state the Scene layer leaves the depth in (ALL_SHADER_RESOURCE, 0xC0): the lane needs a
// StateBefore, and the A3 module's depth is the game's own depth, not the ReShade tap.
#include "re_provider.h"

#include <windows.h>

#include <atomic>
#include <cstdio>

#include "calibrator.hpp"
#include "depth_src.hpp"
#include "fsr2_core.hpp"
#include "gpu1_context.hpp"
#include "diag.hpp"

namespace
{
// [TAA B 2026-12-06] the last frame A identified. Written by the publish (game render thread),
// read by the TAA->DLSS backend at present (same thread). Bounded: one struct, no history.
mgpu_re_frame g_last{};
bool g_last_ok = false;
// [UI 2026-12-06] when the publish last ran, so the panel can say whether A is still feeding rather
// than showing a stale frame as if it were live.
unsigned long long g_last_tick = 0ull;
// [A3 2026-12-24] The RE Scene provider also sees the game's secondary (scope/biometric)
// Scene view at 682x682 on RE4.  The FSR2 pass anchor already refuses such views
// (`fsr2_core::publish_contract`, R381i); A3 had no equivalent gate, so a
// low-resolution secondary view was fed into the owner ledger and closed the
// main 2560x1440 epoch with EPOCH LOST geometry-change.  Keep the main extent
// baseline here and never publish a view at most half of it in either axis or
// area.  This is the same SecondaryView rule the FSR2 chain already applies,
// expressed in render extent because A3's display fields mirror render on RE4.
uint64_t g_a3_main_w = 0ull, g_a3_main_h = 0ull, g_a3_main_area = 0ull;
unsigned g_a3_drop_w = 0u, g_a3_drop_h = 0u;
unsigned long long g_a3_drop_n = 0ull;
}   // namespace

bool mgpu_re_last_frame(mgpu_re_frame *out)
{
    if (out == nullptr || !g_last_ok) return false;
    *out = g_last;
    return true;
}

extern "C" __declspec(dllexport) int __cdecl mgpu_re_provider_publish(const mgpu_re_frame *f)
{
    if (f == nullptr) return 0;

    {
        const unsigned w = f->render_w, h = f->render_h;
        const uint64_t area = static_cast<uint64_t>(w) * static_cast<uint64_t>(h);
        if (w != 0u && h != 0u && g_a3_main_area != 0ull)
        {
            const bool secondary =
                (static_cast<uint64_t>(w) * 2u <= g_a3_main_w) ||
                (static_cast<uint64_t>(h) * 2u <= g_a3_main_h) ||
                (area * 2u <= g_a3_main_area);
            if (secondary)
            {
                ++g_a3_drop_n;
                if (g_a3_drop_n == 1ull || w != g_a3_drop_w || h != g_a3_drop_h)
                {
                    g_a3_drop_w = w; g_a3_drop_h = h;
                    char l[360];
                    snprintf(l, sizeof l,
                             "[MGPU][REP] secondary Scene view %ux%u not published (main %llux%llu): "
                             "A3 keeps the main contract epoch; the low-res view is the game's own second view.",
                             w, h, (unsigned long long)g_a3_main_w, (unsigned long long)g_a3_main_h);
                    mgpu::diag::info(l);
                }
                return 0;
            }
        }
        if (area > g_a3_main_area)
        {
            g_a3_main_w = w; g_a3_main_h = h; g_a3_main_area = area;
        }
    }

    // [TAA B 2026-12-06] A's identification handoff, kept beside (not instead of) the table publish.
    // The TAA->DLSS backend reads this; the consumers never do. Same thread (render -> present).
    g_last = *f;
    g_last_ok = true;
    g_last_tick = GetTickCount64();

    mgpu::calibrator::table t{};
    t.color = f->color;
    t.depth = f->depth;
    t.mvec = f->mvec;
    t.mv_scale_x = f->mv_scale_x;
    t.mv_scale_y = f->mv_scale_y;
    t.jitter_x = f->jitter_x;
    t.jitter_y = f->jitter_y;
    t.reset = f->reset;
    t.render_w = f->render_w;
    t.render_h = f->render_h;
    t.display_w = f->display_w;
    t.display_h = f->display_h;
    t.sub_w = f->render_w;
    t.sub_h = f->render_h;
    t.depth_inverted = f->depth_inverted;
    t.mv_low_res = f->mv_low_res;
    t.mv_jittered = f->mv_jittered;
    t.have = mgpu::calibrator::KEY_COLOR | mgpu::calibrator::KEY_DEPTH | mgpu::calibrator::KEY_MVEC |
             mgpu::calibrator::KEY_MV_SCALE | mgpu::calibrator::KEY_JITTER | mgpu::calibrator::KEY_RESET |
             mgpu::calibrator::KEY_RENDER_EXT | mgpu::calibrator::KEY_DISPLAY_EXT | mgpu::calibrator::KEY_FLAGS;
    // [TAA B 2026-12-06] A's table publish is the FEED half of A. With TaaBackendBridge=1, B owns the
    // image and C feeds the consumers from the DLSS evaluate; A keeps only the identification (the
    // Scene-layer handles the adapter reads) and must not publish a second table: one source at a time.
    // [OWNER 2026-12-23] B (FSR2->DLSS) is the contract owner when FfxBackend=1
    // (or FfxReplace=2) AND the FSR2 chain is actually armed. The game publishes
    // two different contract sets on RE4: this A3 scene probe (RE handles) and
    // the FSR2 pass chain (chain handles). Both writing the one calibrator table
    // let the RE probe overwrite the chain's declaration between samples
    // (R139b SAME=NO at f=2701, 2026-12-23). Keep the identity handoff, the
    // [REP] probe, last-frame/tick and the camera publication below; only the
    // duplicate table publish is withheld while B owns the contract.
    const bool b_owns = mgpu::fsr2core::dlss_backend_owns_contract();
    const bool chain_owns = mgpu::fsr2core::chain_will_publish();
    if (b_owns)
    {
        static std::atomic<bool> said_owner{false};
        if (!said_owner.exchange(true, std::memory_order_relaxed))
            mgpu::diag::info("[MGPU][REP] table publish suppressed: FfxBackend=1 / FSR2->DLSS B route owns "
                             "the contract for this session. Identity/last-frame/camera probe kept; one writer for the table.");
    }
    else if (chain_owns)
    {
        // [OWNER 2026-12-23] The active FSR2 pass chain is the contract owner
        // in the direct A route too, not only under the DLSS B backend.  The
        // A3 provider stays the identity/camera probe; letting it publish a
        // second table here is the same two-writer race ARCH-008 closed for B.
        static std::atomic<bool> said_chain{false};
        if (!said_chain.exchange(true, std::memory_order_relaxed))
            mgpu::diag::info("[MGPU][REP] table publish suppressed: the active FSR2 pass chain owns the "
                             "contract table (A or B route). Identity/last-frame/camera probe kept.");
    }
    const bool pub = (mgpu::gpu1::taa_backend_bridge() == 0 && !chain_owns)
                         ? mgpu::calibrator::publish_external(t, 5u)
                         : false;

    // ---- WITHDRAWN 2026-12-06 20:10: THE A3 DEPTH DECLARATION IS OFF ----
    // The declaration was right; the TRANSPORT was not. on_declared_external records its copy on
    // the command list the A3 module hands over, and on RE2 that is REFramework's m_copiers[0] -
    // a list whose only execute() sits behind TemporalUpscaler::on_early_present's `!m_backend_loaded`
    // return. This title has no upscale backend ("No upscale methods are available, TemporalUpscaler
    // will not work", framework log 19:52:01.713), so nothing ever closes or submits it and the
    // consumer was handed an ALL-ZERO depth for every frame since 18:57:
    //   [R811b] src=declared zero=100.0% 8/8 ([R244] UNDECIDED, uniformly cleared)
    // The tap already delivers the game's own depth in real bytes on the proven ReShade
    // finish-effects copy (dllmain.cpp:4421-4426 -> stream_on_finish_effects):
    //   [R811b] src=tap zero=4.4% p50=0.001910 (18:39) / p50=0.001752 (18:55)
    // Depth goes back to that route. Re-enable only together with a list that is actually submitted.
#if 0
    if (f->depth != 0ull && f->cmd_list != nullptr && f->render_w != 0u && f->render_h != 0u)
    {
        mgpu::depthsrc::on_declared_external(f->cmd_list, f->depth, 0xC0u, f->render_w, f->render_h);
    }
#endif

    // [A3 2026-12-06 20:15] THE A3 MODULE'S COMMAND LIST IS NO LONGER USED FOR COPIES.
    // The withdrawal note above covers the depth half. The vector half below had the same shape:
    // the copy was recorded on m_copiers[0] (never submitted on this title), so it delivered no
    // bytes - and because stream_mvec_copy marks the slot valid at RECORD time, it also claimed
    // "vectors landed" before anything reached the GPU. The copy now happens on ReShade's
    // finish-effects list in dllmain.cpp ([R139c]) through the same stream_mvec_copy_declared.
    // This file is identification only: the table publish above, the camera below.
#if 0
    if (f->mvec != 0ull && f->cmd_list != nullptr)
    {
        mgpu::gpu1::stream_mvec_copy(f->cmd_list, f->mvec);
    }
#endif


    // The camera, through the channel that already exists for a pass's SceneInfo (M2): the RE
    // Engine's own view/projection matrices are the same statement the XeFG guide asks for, so
    // publish_camera_external carries them to gpu1_context's [XFG] feed. Zero matrices = not stated.
    if (f->view[0] != 0.0f || f->proj[0] != 0.0f)
    {
        mgpu::calibrator::cam c{};
        memcpy(c.view_to_clip, f->proj, sizeof c.view_to_clip);
        c.v2c_ok = true;
        memcpy(c.world_to_view, f->view, sizeof c.world_to_view);
        c.w2v_ok = true;
        c.near_v = f->near_v;
        c.far_v = f->far_v;
        c.vfov = f->vfov;
        c.aspect = f->aspect;
        c.lens_ok = (f->near_v > 0.0f && f->far_v > f->near_v && f->vfov > 0.0f && f->aspect > 0.0f);
        c.src = 2;
        (void)mgpu::calibrator::publish_camera_external(c);
    }

    static unsigned long long n = 0ull;
    const unsigned long long i = ++n;
    if (i == 1ull || (i % 600ull) == 0ull)
    {
        char l[520];
        snprintf(l, sizeof l,
                 "[MGPU][REP] publish=%d src=5 color=0x%llx/%ux%u/f%u depth=0x%llx/%ux%u/f%u "
                 "mvec=0x%llx/%ux%u/f%u render=%ux%u display=%ux%u scale=%g/%g jitter=%g/%g frame=%u "
                 "cmd_list=%p",
                 pub ? 1 : 0,
                 (unsigned long long)f->color, f->color_w, f->color_h, f->color_fmt,
                 (unsigned long long)f->depth, f->depth_w, f->depth_h, f->depth_fmt,
                 (unsigned long long)f->mvec, f->mvec_w, f->mvec_h, f->mvec_fmt,
                 f->render_w, f->render_h, f->display_w, f->display_h,
                 f->mv_scale_x, f->mv_scale_y, f->jitter_x, f->jitter_y, f->frame, f->cmd_list);
        mgpu::diag::info(l);
    }
    return pub ? 1 : 0;
}


// [UI 2026-12-06] THE SINGLE-PANEL HANDOFF (see ui_bridge.h). This lives here because re_provider.cpp
// is the file that already speaks to the framework module; the state is two atomics and nothing else.
#include "ui_bridge.h"

#include <atomic>

namespace mgpu
{
namespace ui_bridge
{
namespace
{
std::atomic<int> g_rf_menu{0};
std::atomic<int> g_rf_request{0};
}   // namespace

bool rf_menu_open() { return g_rf_menu.load(std::memory_order_relaxed) != 0; }
void set_rf_menu_open(bool on) { g_rf_menu.store(on ? 1 : 0, std::memory_order_relaxed); }
void request_rf() { g_rf_request.store(1, std::memory_order_relaxed); }
bool take_rf_request() { return g_rf_request.exchange(0, std::memory_order_relaxed) != 0; }
}   // namespace ui_bridge
}   // namespace mgpu

extern "C" __declspec(dllexport) void __cdecl mgpu_ui_rf_menu(int on)
{
    mgpu::ui_bridge::set_rf_menu_open(on != 0);
}

extern "C" __declspec(dllexport) int __cdecl mgpu_ui_take_rf_request()
{
    return mgpu::ui_bridge::take_rf_request() ? 1 : 0;
}
// [UI 2026-12-06] THE ONE ROW THAT MATTERS FROM THE FRAMEWORK'S PANEL: what A is publishing right now.
// The depth/vector identification runs automatically (TemporalUpscaler's Scene publish), so the panel
// only has to SHOW it: sizes, formats, the frame number A stamped, and how long ago it arrived. This
// is what replaces the framework's menu in the single-panel build - the feature, not its checkbox.
#include <windows.h>

extern "C" __declspec(dllexport) int __cdecl mgpu_re_last_frame_info(int *render_w, int *render_h,
                                                                     int *depth_fmt, int *mvec_fmt,
                                                                     int *color_fmt, unsigned *frame,
                                                                     unsigned *age_ms)
{
    mgpu_re_frame f{};
    if (!mgpu_re_last_frame(&f)) return 0;

    if (render_w != nullptr) *render_w = (int)f.render_w;
    if (render_h != nullptr) *render_h = (int)f.render_h;
    if (depth_fmt != nullptr) *depth_fmt = (int)f.depth_fmt;
    if (mvec_fmt != nullptr) *mvec_fmt = (int)f.mvec_fmt;
    if (color_fmt != nullptr) *color_fmt = (int)f.color_fmt;
    if (frame != nullptr) *frame = f.frame;
    if (age_ms != nullptr)
    {
        const unsigned long long now = GetTickCount64();
        *age_ms = (unsigned)((now >= g_last_tick) ? (now - g_last_tick) : 0ull);
    }
    return 1;
}
// [ARM 2026-12-07] DETERMINISTIC ARM, CALLED BY THE FRAMEWORK. The bridge's own arm is a heuristic
// (frame count + "the swapchain has been quiet for 3 s"); on this title the game's window/chain
// settles later than that, so the same binary sometimes arms before the rebuild and sometimes across
// it - one run has the neural picture, the next does not. The REFramework side knows when a real
// gameplay scene has rendered, so it asks for the arm at that moment instead. This is the same entry
// the panel's START NOW button and the hotkey use (gpu1::ui_request_arm), so there is one arm path.
extern "C" __declspec(dllexport) void __cdecl mgpu_re_arm_now()
{
    mgpu::diag::info("[MGPU][ARM] external mgpu_re_arm_now (REFramework scene notification) requested; "
                     "ArmMode=manual ignores it, ArmMode=auto may start a fresh arm.");
    mgpu::gpu1::ui_request_arm();
}
