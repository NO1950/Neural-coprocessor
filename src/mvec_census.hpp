// mvec_census.hpp - R253: what a D3D11 title exposes for motion vectors.
//
// DX11_CONTRACT_LEDGER.md section 13. The no-contract vector ladder is
//   rung 1 TAP       the game's own velocity target (needs: one exists)
//   rung 2 CAMERA    vectors from the game's camera, per-title profile
//                    (needs: the constant buffer that carries it)
//   rung 3 ESTIMATE  motion estimation from the transported colour
// This module answers the two "needs" by watching, not by touching:
//   RT census  every two-channel render-target texture of screen size
//              (created, bound as a render target, destroyed), with how
//              many frames it is bound in and where in the frame.
//   RT table   [RT-TABLE 2026-12-11] with MVecCensus=1, EVERY texture_2d
//              that can be written (render target, unordered access or
//              depth stencil usage), formats unfiltered: size, format,
//              channel count, heap, level/layer count, the view kinds
//              created for it, and its real RTV/DSV bind counts. At most
//              200 lines per session, one line per resource, printed when
//              the resource has evidence of use (bound in >= 30 frames) or
//              after 1500 frames unbound as NEVER-BOUND. This exists
//              because the two-channel gate above is what hid BO3's field:
//              "two-channel screen-sized render targets seen: 0" for three
//              thousand frames. Answers: four channels or half resolution;
//              written through a UAV (RTV binds 0); which texture.
//   CB census  every buffer the game writes from the CPU (Map/Unmap and
//              UpdateSubresource), with how often per frame and whether
//              the bytes changed; at a fixed frame a short dump of the
//              float content of the most active small buffers, which is
//              where a view/projection matrix shows itself.
// OFF unless MVecCensus=1 (one ini read at init). On, it is observe-only:
// it never binds, copies or creates anything on the game's device.
#pragma once

namespace mgpu::mvec_census
{
    // D3D11 game chain at init. Reads MVecCensus; off = one read, nothing
    // registered. Registers its own ReShade events when on.
    void init(unsigned screen_w, unsigned screen_h);
    bool on();
    // Once per game frame from dllmain's D3D11 finish_effects branch.
    void note_frame();
    void shutdown();

    // [CAM-PUB 2026-12-11] P1a's second half: hand the identified camera to the FG feed.
    // Called once per game frame from dllmain's D3D11 branch, right after the frame is sealed.
    // Publishes the title's own view->clip (the 16 floats at the offset [R253][CAM] named) through
    // calibrator::publish_camera_external - the reader gpu1_context's XeFG feed already falls back
    // to. No-op until an analysis has named a candidate, and on any frame whose block was not
    // written in the last two (a stale block is not this frame's camera). lens_ok/basis_ok stay
    // false on purpose: this provider states a matrix, not a lens or a view basis.
    void publish_camera();

    // R254: THE TAP (rung 1). MVecTap=1 turns the census machinery on even
    // with MVecCensus=0 (no reports) and makes tap_candidate() answer: the
    // live two-channel target bound in the most frames so far, but only if
    // it was bound in the CURRENT game frame (a menu frame that did not write
    // it is "no vectors", not stale ones). 0 = none this frame. The handle is
    // the native ID3D11Resource*, which is what dx11producer::on_mvec takes.
    bool tap_on();
    void tap_enable_live();   // R278d: the first-launch learning switches the tap on in-session
    unsigned long long tap_candidate(unsigned *w, unsigned *h, unsigned *fmt,
                                     unsigned long long *frames_bound, unsigned long long *frames_total);

    // P3 (2026-12-08): the frame at which this title FIRST produced a two-channel screen-sized
    // render target, or 0 while it never has. Rung 1's candidates only exist once the game
    // renders a scene that writes one, so until then "no vectors yet" is a statement about the
    // menu, not about the title. The vector hold's budget counts from this frame (see
    // gpu1_context's mvec_hold_from_scene); a title that never produces one is unaffected.
    // Cheap and lock-free in practice: the RT census is registered on every D3D11 chain.
    unsigned long long first_candidate_frame();

    // ---- P1a (2026-12-08): the camera candidate and its three self-checks ----
    //
    // Rung 2 of the no-contract ladder needs "the constant buffer that carries the camera".
    // The census could already say "written every frame, content changes on every write",
    // which describes a camera AND every per-material block alike; R259 answered that with
    // a hex dump for a human. P1a answers it with the three checks Luma's UE module runs
    // before it believes a buffer is the camera, and prints one line per candidate:
    //
    //   [MGPU][R253][CAM] f=<frame> #<index> 0x<handle> size=<bytes> updf=.. chg=..
    //       | quad=OK@<float offset> proj=OK@<float offset>/row|col jit=OK(v,v lim L)
    //       | VERDICT=camera | VERDICT=no
    //
    //   1. quad   a float4 (w, h, 1/w, 1/h) that is self-consistent and whose aspect matches
    //             the chain. Pins the extent without trusting a header or a profile.
    //             (Luma: Unreal Engine/main.cpp:79-96, IsViewSizeInvSize.)
    //   2. proj   a 4x4 whose x depends only on x and y only on y, with no x/y translation in
    //             the translation row, and which of the two readings (row/column vectors) it is.
    //             (Reuses the predicate in camera_provider.cpp:51-57.)
    //             (Luma: Unreal Engine/main.cpp:49-68, MatrixLikeProjection.)
    //   3. jit    the projection's x/y offset terms are in the sub-pixel band |m| <= 2/render.
    //             (Luma: main.cpp:70-77, ProjectionHasJitter, at 1/render.)
    //
    // KEYS (all absent by default -> nothing is analysed, one ini read each):
    //   MvecCamProbe=1  run the analysis without the full census reports. MVecCensus=1 already
    //                   implies it: an instrument that needs a second key is a trap.
    //   MvecCamCb=N     analyse only the candidate printed as #N (for a second quiet launch).
    //   CamCbTest=1     FAULT INJECTION (METHOD rule 1): the first candidate's quad check is
    //                   forced to fail and the line says INJECTED / NO VERDICT, so the gauge
    //                   can be seen to alarm and a run with the key set is never read as clean.
    //
    // NOT DONE ON PURPOSE: no ini write. A render-thread file write is a new failure mode for
    // a probe whose whole job is to be read-only, and the handle is stable within a session.
}
