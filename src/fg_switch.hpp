#pragma once
// [PORT v2, 2026-11-23] THE SECOND DLSS-G ROUTE - one dispatcher, no third implementation.
//
// FgOurs=1: mgpu::fgx::arm/record/handoff/... go to fgours (our 0.5.1 module, copied
//           verbatim into fg_ours.cpp).
// FgOurs absent: they go to the author's mgpu::fg, byte for byte, with the same
//           arguments - the only cost is one relaxed load and a not-taken branch.
//
// WHY A DISPATCHER AND NOT A THIRD MODULE. The two modules have the same interface by
// construction (both are the same contributed design), so the call sites in
// gpu1_context.cpp / worker.cpp / dllmain.cpp only need to name a different namespace.
// No decision about WHEN to present, WHICH frame, or WHAT the feature is lives here.
//
// The author's 0.6.0-only entry points (stream_scale / forward_take / ahead_take /
// game_present_mark / ui_get / ui_set / ui_display_check) have no counterpart in the
// 0.5.1 module: on our route they are no-ops, which is exactly what "our route does not
// have the forward warp, the ahead list, or the author's panel switches" means.
#include <atomic>

#include "fg_gpu1.hpp"   // the author's route + arm_info
#include "fg_ours.hpp"   // our route

namespace mgpu
{
namespace fgx
{
inline bool ours()
{
    static std::atomic<int> cached{-1};
    const int v = cached.load(std::memory_order_relaxed);
    if (v >= 0) return v == 1;
    const int on = fgours::wanted() ? 1 : 0;
    cached.store(on, std::memory_order_relaxed);
    return on == 1;
}

inline bool on()                       { return ours() ? fgours::on()  : fg::on(); }
inline bool arm(const fg::arm_info &i) { return ours() ? fgours::arm(i) : fg::arm(i); }
inline void record(ID3D12GraphicsCommandList *cl, ID3D12Resource *nf, ID3D12Resource *mv,
                   ID3D12Resource *dp, float el, unsigned long long f)
{
    if (ours()) fgours::record(cl, nf, mv, dp, el, f);
    else        fg::record(cl, nf, mv, dp, el, f);
}
inline bool handoff(float r, float g, float b) { return ours() ? fgours::handoff(r, g, b) : fg::handoff(r, g, b); }
inline void stop()    { if (ours()) fgours::stop();    else fg::stop(); }
inline void release() { if (ours()) fgours::release(); else fg::release(); }

// 0.6.0-only entry points: absent on our route (see the header comment).
inline void stream_scale(float x, float y)                               { if (!ours()) fg::stream_scale(x, y); }
inline void forward_take(ID3D12Resource *mv, ID3D12Resource *dp, ID3D12Resource *gm, float el,
                         unsigned long long f, ID3D12Fence *unpack, unsigned long long unpack_value)
{
    if (!ours()) fg::forward_take(mv, dp, gm, el, f, unpack, unpack_value);
}
inline void ahead_take(ID3D12CommandQueue *queue, ID3D12Resource *mv, ID3D12Resource *dp, ID3D12Resource *gm,
                       float el, unsigned long long f, ID3D12Fence *unpack, unsigned long long unpack_value)
{
    if (!ours()) fg::ahead_take(queue, mv, dp, gm, el, f, unpack, unpack_value);
}
inline void game_present_mark()                                           { if (!ours()) fg::game_present_mark(); }
inline int  ui_get(int what)                                              { return ours() ? 0 : fg::ui_get(what); }
inline int  ui_set(int what, int value)                                   { return ours() ? value : fg::ui_set(what, value); }
inline void ui_set_hud(bool on)                                           { if (ours()) fgours::ui_set_hud(on); else fg::ui_set_hud(on); }
inline bool ui_hud()                                                      { return ours() ? fgours::ui_hud() : fg::ui_hud(); }
inline void ui_set_enabled(bool on)                                       { if (ours()) fgours::ui_set_enabled(on); else fg::ui_set_enabled(on); }
inline bool ui_enabled()                                                  { return ours() ? fgours::ui_enabled() : fg::ui_enabled(); }
// [LIVEMULT 2026-11-28] the panel's 2x/3x/4x rows on BOTH routes. Before this, our route had no
// live multiplier at all, so with FgOurs=1 the row wrote the ini and the picture kept the arm's
// value (measured: the 03:00 run never left 4x). The two implementations differ only in how they
// get the textures: ours has them from the arm, the author's grows them on demand.
inline void ui_set_mult(unsigned n)                                       { if (ours()) fgours::ui_set_mult(n); else fg::ui_set_mult(n); }
inline int  ui_mult()                                                     { return ours() ? fgours::ui_mult() : fg::ui_mult(); }
inline int  ui_display_check(int *disp, int *would)                       { return ours() ? 0 : fg::ui_display_check(disp, would); }
}   // namespace fgx
}   // namespace mgpu
