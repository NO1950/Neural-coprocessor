#pragma once

// MGPU Bridge - declared-source compatibility surface.
//
// This is NOT a source finder:
//  - set_mvec_override()/mvec_source(): the already-declared vector handle from
//    R103 / FFX / FSR2.  No ranking, no lookup, no guess.
//  - R315 barrier/tail delivery on that declared source (MVecBarrierSource=1/2):
//    native NGX/FFX routes still use this declared-source delivery, so it is
//    deliberately kept (it only ever matches the published/declared handle).
//  - depth_source(): the ReShade depth texture exposed by the current depth-tap
//    shader where a preset still uses it; Feeder supplies depth directly.
//  - config readers that native providers still consume (JitterComp,
//    MvecFromEval, SFPath, MVecBarrierSource).

#include <cstdint>

namespace mgpu
{
namespace probe
{

// One-shot at swapchain init: reads the shared config values above and, when
// MVecBarrierSource=1/2 and a transport hook exists, registers on_barrier.
void init();

int jitter_mode();
int eval_copy_mode();
int sf_path_mode();

void set_mvec_override(unsigned long long handle);
void clear_mvec_override();
unsigned long long mvec_source();

// R315 native declared-source delivery.  The barrier handler matches ONLY the
// published/declared source (g_mvec_src set by set_mvec_override), never a
// census candidate.
int mvec_barrier_source();
unsigned long long mvec_barrier_source_fires();
void r315_set_transition(bool on);
void r315_tail_copy(void *command_list_ptr);
unsigned long long r315_tail_copies();

void note_frame();
void note_effects(void *effect_runtime_ptr, void *command_list_ptr);
unsigned long long depth_source();

// R315 needs the transport hook installed by dllmain.
void set_mvec_hook(void (*fn)(void *cmd_list_native, unsigned long long resource));

void shutdown();

} // namespace probe
} // namespace mgpu
