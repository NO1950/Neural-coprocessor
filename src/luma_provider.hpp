// luma_provider.hpp - [LUMA-PUB 2026-12-12] the LUMA publisher, as a PEER of the five
// existing ones (NGX=1 / FFX=2 / FSR2 pass-hash=3 / legacy FSR2=4 / RE Scene=5).
//
// The chain this belongs to is  identify -> publish -> existing transport -> consumer.
// The existing publishers all write the ONE calibrator::table through publish_external()
// and the transport reads that table; no new path. This module is the sixth of them, and
// its job is the part the tap never did: IDENTIFY the title's own depth and velocity
// resources by the shader that writes them (Luma's model), instead of guessing from a
// render target's shape.
//
// THIS FILE STARTS WITH THE IDENTIFICATION HALF ONLY (LumaId=1, read-only): it hashes the
// shader bytecode ReShade reports, tracks which shader is bound at each draw/dispatch, and
// prints what that draw writes. It creates, binds, copies and publishes NOTHING yet. When
// the log names the pass, the publication half (src=7, KEY_DEPTH/KEY_MVEC/...) is the next
// commit.
#pragma once

namespace mgpu::luma
{
    // Reads LumaId. Off (absent or 0): one ini read, no event registered, no cost.
    void init();
    void shutdown();
    bool on();
}
