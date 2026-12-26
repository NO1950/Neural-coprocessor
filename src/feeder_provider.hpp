// MGPU Bridge - [FEEDER 2026-12-24] synthetic guide provider for no-contract old games.
//
// This is the first, intentionally small slice of the DLSS5-Feeder port:
// a Feeder-style built-in optical-flow shader + ReShade generic depth produce
// DLSS5_MV (RG16F, pixels) and DLSS5_Depth (R32F, raw depth).  We publish those
// as a normal `calibrator::table` owner (src=8, evidence=1) and let the existing
// transport / Seal v4 / GuideRecord / NR / XeFG consume them.
//
// It deliberately does NOT run NGX, DLAA, a neural consumer, or write the
// backbuffer.  Feeder's own add-on / host / UI / other platforms are not part
// of this module.  DX11 first: the producer owns the D3D12 device on the game
// adapter and its shared carriers are the resources the owner table declares.
//
// OFF unless Feeder=1 AND the existing strict declared-depth route is on
// (DepthContract=1, or DepthSource=1/4).  An unconfigured run is untouched.
#pragma once

#include <cstdint>

namespace mgpu::feeder
{
bool enabled();   // Feeder=1 in mgpu.ini (cached; one ini read for the process)
bool active();    // enabled AND the strict declared-depth route is configured

// Called from dllmain's D3D11 finish-effects branch BEFORE dx11_producer::
// on_finish_effects.  Resolves DLSS5_MV / DLSS5_Depth from the game's ReShade
// runtime, checks their description against the backbuffer, and remembers the
// native D3D11 textures for dx11_producer to copy into its shared carriers.
// Returns true only when both guide textures are present and well-formed.
// No ReShade type in the signature (effect_runtime arrives as void*, the same
// rule probe::note_effects follows).
bool prepare_d3d11(void *effect_runtime, unsigned backbuffer_w, unsigned backbuffer_h,
                   unsigned backbuffer_fmt);

// Native ID3D11Texture2D* of this frame's validated guide textures, or nullptr.
void *dx11_depth_texture();
void *dx11_mvec_texture();
bool   dx11_valid();

// Called from dx11_producer on its D3D12 command list, after the shared
// carriers exist and the D3D11->D3D12 wait has completed, BEFORE
// stream_on_finish_effects.  Publishes one src=8 table per frame using the
// same-frame D3D12 colour/depth/MV carrier handles (not the D3D11 originals:
// the owner ledger and stream_mvec_copy compare D3D12 handles).  Refuses to
// publish while another guide owner is bound or has been seen in this process.
bool publish_dx11_carriers(void *color_carrier12, void *depth_carrier12,
                           void *mvec_carrier12, unsigned width, unsigned height);

}   // namespace mgpu::feeder
