// MGPU Bridge - [2026-11-11] the presenter API, INERT.
//
// WHAT HAPPENED TO THE LAYER. 0.5.1's shipping path presents the neural frame on the
// author's own chain; the XeSS-FG display layer (display_ref.cpp, display_layer.inc,
// xefg_display.inc, presenter.cpp, presenter_host.cpp) was the fork's frame-generation
// arm and is not part of this build any more. Those files are archived, byte for byte,
// under 帧生成拆除计划存档\呈现层_20261111\. What is left is this file: every symbol the
// rest of the add-on still calls, defined to its "layer not present" answer.
//
// WHY A STUB AND NOT A DELETION OF THE CALL SITES: the call sites are the bridge's
// existing conditionals (presenter_owns_output(), disp_alive(), the panel hand-back,
// teardown ordering). They all already have a "no layer" branch, because every absence
// path shipped before the layer existed. Removing them would be a rewrite of the
// presentation decisions; pointing them at the false answer keeps the decisions and
// removes the layer. presenter_owns_output() is false, disp_alive() is false, and every
// request is a no-op - the same state as FgDisp=0 in the fork.
//
// presenter.hpp stays because it carries disp_fg_in/disp_fg_params, which are the shapes
// the FG path fills before asking the layer. No implementation of the layer is linked.
#include "presenter.hpp"

#include <atomic>
#include <cstdio>

namespace mgpu
{
namespace presenter
{
namespace
{
double now_ms()
{
    LARGE_INTEGER f{}, c{};
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    return (f.QuadPart > 0) ? ((double)c.QuadPart * 1000.0 / (double)f.QuadPart) : 0.0;
}
}   // namespace

void set_hooks(const hooks &) {}

bool enabled() { return false; }
bool shadow_only() { return false; }

bool disp_init(ID3D12Device *, ID3D12CommandQueue *, UINT, UINT, DXGI_FORMAT) { return false; }

bool disp_push(ID3D12Resource *, D3D12_RESOURCE_STATES, double, int, int, int, double,
               const disp_fg_in *, const disp_fg_params *, unsigned, bool)
{
    return false;
}

void     disp_set_pace(int) {}
int      disp_pace() { return 0; }
unsigned disp_burst_id()
{
    static std::atomic<unsigned> id{0};
    return id.fetch_add(1u, std::memory_order_relaxed) + 1u;
}
bool disp_alive() { return false; }
bool disp_on_screen() { return false; }
void disp_stop() {}
void disp_note_teardown() {}
void disp_begin_dying() {}
void disp_set_zombie_kill_ms(int) {}
bool disp_zombie_kill_now() { return false; }
bool disp_owns_swapchain(void *) { return false; }
void disp_set_panel(bool) {}
void disp_set_panel_live(bool) {}
void disp_b1_panel_set(bool) {}
bool disp_b1_panel_live() { return false; }
bool panel_live() { return false; }
double disp_now_ms() { return now_ms(); }
double disp_since_last_ms() { return 1.0e9; }
double disp_source_period_ms() { return 0.0; }
double disp_vblank_ms() { return 0.0; }
double disp_vblank_ref_ms() { return -1.0; }
unsigned disp_backoff_take() { return 0u; }
}   // namespace presenter
}   // namespace mgpu

// ---------------------------------------------------------------------------
// [2026-11-11] THE XeSS-FG SLICE'S C ENTRY POINTS, ALSO INERT.
//
// These were defined by display_ref.cpp (archived). gpu1_context.cpp declares them itself as
// free functions and calls them from present_frame / the chain-creation path, so the linker
// needs the exact same mangled names. Every answer is the "provider not present" one:
//
//   handover_wanted() == false  -> the chain-creation path never asks the provider to create
//                                  the window's only swap chain; the author chain is used.
//   gen_active()      == false  -> the per-present tag block never runs.
//   gen_tag_ex()      == 0      -> (defensive) a tag that cannot be made is a frame without
//                                  generation, which is the pre-XeFG behaviour.
// ---------------------------------------------------------------------------
struct disp_fg_params;

extern bool mgpu_xefg_handover_wanted() { return false; }
extern bool mgpu_xefg_display_handover(ID3D12Device *, ID3D12CommandQueue *, HWND,
                                       const DXGI_SWAP_CHAIN_DESC1 *, IDXGIFactory2 *,
                                       IDXGISwapChain1 **, IDXGISwapChain3 **, const char *)
{
    return false;
}
extern bool mgpu_xefg_gen_active() { return false; }
extern int  mgpu_xefg_gen_tag_ex(ID3D12CommandList *, unsigned, const disp_fg_params *,
                                 ID3D12Resource *, unsigned, ID3D12Resource *, unsigned,
                                 unsigned, unsigned)
{
    return 0;
}
extern int  mgpu_xefg_gen_tag(ID3D12CommandList *, unsigned, const disp_fg_params *,
                              ID3D12Resource *, ID3D12Resource *)
{
    return 0;
}
extern int  mgpu_xefg_gen_tag(ID3D12CommandList *, unsigned,
                              const mgpu::presenter::disp_fg_params *,
                              ID3D12Resource *, ID3D12Resource *)
{
    return 0;
}
extern void mgpu_xefg_gen_set_present_id(unsigned) {}
extern void mgpu_xefg_gen_after_present(unsigned *, int *gen_result, unsigned *gen_enabled)
{
    if (gen_result != nullptr) *gen_result = 0;
    if (gen_enabled != nullptr) *gen_enabled = 0u;
}
extern void mgpu_xefg_apply_mode() {}
extern void mgpu_xefg_smoke_start(ID3D12Device *, const char *) {}
