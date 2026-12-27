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
bool enabled();   // Feeder=1 in mgpu.ini (cached per explicit End arm; re-read on the next arm)
bool active();    // enabled AND the strict declared-depth route is configured

// [FEEDER-UNIFY 2026-12-27] Own the DLSS5_Feed.fx technique as part of
// Feeder's lifecycle instead of a per-game preset choice.  Called on the GAME
// runtime's finish_effects every frame.  The effect runs only while Feeder can
// actually be the guide source: Feeder=1, the bridge is arming/armed, and no
// native owner/contract is present.  It is switched OFF when a native owner
// wins, while the bridge is OFF/unarmed, and when Feeder=0 - so the optical
// flow never white-runs on GPU 0.  ReShade must have loaded DLSS5_Feed.fx
// (the single preset lists it, or SkipLoadingDisabledEffects=0); otherwise
// this is a no-op and prepare_* reports the usual technique-missing reason.
void reconcile_technique(void *effect_runtime);

// Called from dllmain's D3D11 finish-effects branch BEFORE dx11_producer::
// on_finish_effects.  Resolves DLSS5_MV / DLSS5_Depth from the game's ReShade
// runtime, checks their description against the backbuffer, and remembers the
// native D3D11 textures for dx11_producer to copy into its shared carriers.
// Returns true only when both guide textures are present and well-formed.
// No ReShade type in the signature (effect_runtime arrives as void*, the same
// rule probe::note_effects follows).
bool prepare_d3d11(void *effect_runtime, unsigned backbuffer_w, unsigned backbuffer_h,
                   unsigned backbuffer_fmt);

// D3D12 backend of the SAME SRC_FEEDER=8 guide provider.  ReShade's effect
// textures already live on the game's D3D12 device, so there is no D3D11
// producer/carrier hop: validate the native DLSS5_MV/DLSS5_Depth resources,
// publish the same src=8 table with the game backbuffer as color, then record
// the existing depth-declared and vector copies on ReShade's finish-effects
// list.  The table/owner/epoch/Seal/GuideRecord route is unchanged.
// command_list is the reshade::api::command_list* native ID3D12GraphicsCommandList.
bool prepare_d3d12(void *effect_runtime, void *command_list,
                   unsigned long long color_handle, unsigned backbuffer_w,
                   unsigned backbuffer_h, unsigned backbuffer_fmt);
void *dx12_depth_texture();
void *dx12_mvec_texture();
bool   dx12_valid();

// Native ID3D11Texture2D* of this frame's validated guide textures, or nullptr.
void *dx11_depth_texture();
void *dx11_mvec_texture();
bool   dx11_valid();

// Called from dx11_producer on its D3D12 command list, after the shared
// carriers exist and the D3D11->D3D12 wait has completed, BEFORE
// stream_on_finish_effects.  Publishes one src=8 table per frame using the
// same-frame D3D12 colour/depth/MV carrier handles (not the D3D11 originals:
// the owner ledger and stream_mvec_copy compare D3D12 handles).  Refuses to
// publish while another guide owner is bound or has been seen in this arm.
bool publish_dx11_carriers(void *color_carrier12, void *depth_carrier12,
                           void *mvec_carrier12, unsigned width, unsigned height);

}   // namespace mgpu::feeder
