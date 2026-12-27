// ---------------------------------------------------------------------------
// calibrator.cpp - NGX parameter-table capture + one-publisher contract.
//
// [CALIB-PURGE 2026-12-27] The old calibrator installer is DELETED: no IAT
// swaps, no GetProcAddress interception, no writable-data scans, no private
// copy/sentinel probes, no TraceNvapi. Those wrote memory in other modules and
// caused repeated game crashes. Table capture is now armed ONLY from the NGX
// inline hook (alt_ngx_hook.cpp), through arm_external()/external_*(), and is
// always live: no Calib/CalibRung/CalibProbe key is parsed.
//
// The retained mechanism reads NVSDK_NGX_Parameter blocks from the game's own
// NGX Create/Evaluate calls, stores the scene table, and lets NR/MVec/depth and
// XeFG consume it under the single-owner-per-epoch ledger. FFX/FSR2/RE/Feeder
// publish through publish_external() into the same table and owner ledger.
// ---------------------------------------------------------------------------

#include "calibrator.hpp"
#include "diag.hpp"
#include "fg_map.hpp"   // D2.0 NR step one (NRFrameFilter=1), read only; off = one load per call site
#include "t119_keys.hpp"   // R300 (T1.19, Dom): R300b SceneHandleSet, R300f2 FeatureDiag - absent = off

#include <d3d12.h>

#include <atomic>
#include <cstdio>
#include <cstring>
#include <mutex>

// The pinned NGX headers, fetched by CI at NGX_SHA and flattened to ext/ngx.
// nvsdk_ngx_d3d12.h does not exist in that tree; the D3D12 entry points are
// declared in nvsdk_ngx.h itself. Same include this project already uses.
#include "../ext/ngx/nvsdk_ngx.h"
#include "../ext/ngx/nvsdk_ngx_defs_dlssg.h"   // D2.0 NR step one: frame generation's public parameter names
#include "depth_src.hpp"   // R376: the game's own depth at the DLSS evaluate. Off unless DepthSource=1
#include <vector>

namespace mgpu
{
namespace calibrator
{
namespace
{

// ---- KEY NAMES, EVERY ONE CHECKED AGAINST THE PINNED HEADER ----
//
// R101a. The first draft of this file wrote these from memory and hedged the
// uncertain ones with #ifdef fallbacks to string literals. One of them was
// wrong in a way no fallback could catch: there is no
// NVSDK_NGX_Parameter_DLSS_Depth_Inverted. Depth inversion is bit 3 of the
// CREATE FLAGS, not a per-frame key - so the fallback string would have read
// back as "absent" on every title forever, and the have-bits would have
// reported that absence as a fact about the game.
//
// So the fallbacks are gone. Every name below is the macro as it appears in
// NVIDIA/DLSS include/nvsdk_ngx_defs.h at the SHA build.yml pins, READ from
// the file rather than recalled. If the pin moves and a name moves with it,
// this is a compile error - which is the failure we want, not a field that
// quietly stops being populated.
//
// Note NVSDK_NGX_Parameter_DLSS_Input_MV_SubrectBase_X: the macro has no
// underscore before Base even though its string value does. That asymmetry is
// in the header, not a typo here.
#define K_COLOR  NVSDK_NGX_Parameter_Color
#define K_DEPTH  NVSDK_NGX_Parameter_Depth
#define K_MVEC   NVSDK_NGX_Parameter_MotionVectors
#define K_OUTPUT NVSDK_NGX_Parameter_Output
#define K_MVSX   NVSDK_NGX_Parameter_MV_Scale_X
#define K_MVSY   NVSDK_NGX_Parameter_MV_Scale_Y
#define K_JX     NVSDK_NGX_Parameter_Jitter_Offset_X
#define K_JY     NVSDK_NGX_Parameter_Jitter_Offset_Y
#define K_RESET  NVSDK_NGX_Parameter_Reset
#define K_W      NVSDK_NGX_Parameter_Width
#define K_H      NVSDK_NGX_Parameter_Height
#define K_OW     NVSDK_NGX_Parameter_OutWidth
#define K_OH     NVSDK_NGX_Parameter_OutHeight
#define K_FLAGS  NVSDK_NGX_Parameter_DLSS_Feature_Create_Flags
#define K_QUAL   NVSDK_NGX_Parameter_PerfQualityValue
#define K_SUB_W  NVSDK_NGX_Parameter_DLSS_Render_Subrect_Dimensions_Width
#define K_SUB_H  NVSDK_NGX_Parameter_DLSS_Render_Subrect_Dimensions_Height
#define K_CSX    NVSDK_NGX_Parameter_DLSS_Input_Color_Subrect_Base_X
#define K_CSY    NVSDK_NGX_Parameter_DLSS_Input_Color_Subrect_Base_Y
#define K_DSX    NVSDK_NGX_Parameter_DLSS_Input_Depth_Subrect_Base_X
#define K_DSY    NVSDK_NGX_Parameter_DLSS_Input_Depth_Subrect_Base_Y
#define K_MSX    NVSDK_NGX_Parameter_DLSS_Input_MV_SubrectBase_X
#define K_MSY    NVSDK_NGX_Parameter_DLSS_Input_MV_SubrectBase_Y
#define K_OSX    NVSDK_NGX_Parameter_DLSS_Output_Subrect_Base_X
#define K_OSY    NVSDK_NGX_Parameter_DLSS_Output_Subrect_Base_Y
#define K_DYN_MINW NVSDK_NGX_Parameter_DLSS_Get_Dynamic_Min_Render_Width
#define K_DYN_MINH NVSDK_NGX_Parameter_DLSS_Get_Dynamic_Min_Render_Height
#define K_DYN_MAXW NVSDK_NGX_Parameter_DLSS_Get_Dynamic_Max_Render_Width
#define K_DYN_MAXH NVSDK_NGX_Parameter_DLSS_Get_Dynamic_Max_Render_Height

// ---- The two entry points we care about, spelled exactly as resolved ----
const char *const NAME_EVAL   = "NVSDK_NGX_D3D12_EvaluateFeature";
const char *const NAME_CREATE = "NVSDK_NGX_D3D12_CreateFeature";
// R183. The third entry point, and it is here for one reason: 86 CreateFeature
// calls in one session could be 86 leaks or 86 matched pairs and nothing in any
// log distinguishes them. Counting releases is what makes "live" a number.
const char *const NAME_RELEASE = "NVSDK_NGX_D3D12_ReleaseFeature";
// R232 (DX11 contract, A1). The same three on D3D11: a D3D11 title with a
// DLSS contract (Rise of the Tomb Raider, nvngx_dlss 2.3.2) resolves these
// through the same GetProcAddress route. The parameter block is the same
// object with the same names; the resources behind the names are
// ID3D11Resource*. The copy goes to the DX11 producer (set_mvec_hook_d3d11),
// which hops it; the D3D12 copy path is untouched.
const char *const NAME_EVAL11    = "NVSDK_NGX_D3D11_EvaluateFeature";
const char *const NAME_CREATE11  = "NVSDK_NGX_D3D11_CreateFeature";
const char *const NAME_RELEASE11 = "NVSDK_NGX_D3D11_ReleaseFeature";

typedef NVSDK_NGX_Result(NVSDK_CONV *pf_evaluate)(
    ID3D12GraphicsCommandList *InCmdList,
    const NVSDK_NGX_Handle *InFeatureHandle,
    const NVSDK_NGX_Parameter *InParameters,
    void *InCallback);

typedef NVSDK_NGX_Result(NVSDK_CONV *pf_create)(
    ID3D12GraphicsCommandList *InCmdList,
    NVSDK_NGX_Feature InFeatureID,
    NVSDK_NGX_Parameter *InParameters,
    NVSDK_NGX_Handle **OutHandle);

typedef NVSDK_NGX_Result(NVSDK_CONV *pf_release)(NVSDK_NGX_Handle *InHandle);

// R232: the D3D11 signatures (nvsdk_ngx.h). Release is the same shape.
typedef NVSDK_NGX_Result(NVSDK_CONV *pf_evaluate11)(
    ID3D11DeviceContext *InDevCtx,
    const NVSDK_NGX_Handle *InFeatureHandle,
    const NVSDK_NGX_Parameter *InParameters,
    void *InCallback);
typedef NVSDK_NGX_Result(NVSDK_CONV *pf_create11)(
    ID3D11DeviceContext *InDevCtx,
    NVSDK_NGX_Feature InFeatureID,
    NVSDK_NGX_Parameter *InParameters,
    NVSDK_NGX_Handle **OutHandle);

// ---- STATE ----

// [CALIB-PURGE 2026-12-27] The legacy installer (IAT swaps, cached-pointer
// data scans, their probes and TraceNvapi) is gone. Table capture is armed
// only by altngx::arm_external; mode 2 = live capture on every game evaluate.
std::atomic<int>  g_mode{0};
std::atomic<bool> g_installed{false};

pf_evaluate g_real_eval  = nullptr;
pf_create   g_real_create= nullptr;
pf_release  g_real_release = nullptr;   // R183
pf_evaluate11 g_real_eval11    = nullptr;   // R232
pf_create11   g_real_create11  = nullptr;   // R232
pf_release    g_real_release11 = nullptr;   // R232
// [NGX-TABLE 2026-12-27] Per-thread originals installed by altngx's detours. The
// inline route can hook several NGX modules at once; one global real pointer per
// API is not sufficient, so a detour borrows its own module/export trampoline
// for the duration of one external_* call. Empty means the ordinary globals.
thread_local pf_evaluate   t_ext_eval12   = nullptr;
thread_local pf_create     t_ext_create12 = nullptr;
thread_local pf_release    t_ext_release12 = nullptr;
thread_local pf_evaluate11 t_ext_eval11   = nullptr;
thread_local pf_create11   t_ext_create11 = nullptr;
thread_local pf_release    t_ext_release11 = nullptr;
std::atomic<unsigned long long> g_evals11{0}, g_copies11{0}, g_skips11{0};   // R232

// Counters. Every one of these answers a question the log would otherwise have
// to guess at, which is the standing rule in this project after R80.
std::atomic<unsigned long long> g_resolved{0};     // capture route armed (1; kept for installed-route readers)
std::atomic<unsigned long long> g_evals{0};        // evaluates intercepted
std::atomic<unsigned long long> g_captures{0};     // evaluates we read
// R825 freshness: completed publications to g_tbl. Increment AFTER g_tbl and
// the g_seq fence are published. g_captures is incremented before store_table()
// finishes and therefore cannot prove that read() will return the new table.
// Ported from the GTA6/VODKA rootfix (2026-12-22, 3cd0c55d) into clean-060.
std::atomic<unsigned long long> g_table_writes{0};
// [N1-b 2026-11-25] ... of which this many came from the game's FRAME GENERATOR (id 11). Its block is not a
// scene declaration: on a title that upscales with FSR it is the only NGX evaluate, and counting it as a scene
// capture made the FSR route stand down for the whole run (measured 22:00: published 524, then 0 for 40 s,
// yielded fg=1152 scene=1). The one-writer rule reads scene_captures() - fg_captures().
std::atomic<unsigned long long> g_fg_captures{0}; // evaluates read from the frame generator (not a scene table)
// R283: the thread of the evaluates capture() reads (own_reflex's thread guard).
std::atomic<unsigned long> g_eval_tid_first{0}, g_eval_tid_last{0};
std::atomic<unsigned>      g_eval_tid_changes{0};
std::atomic<unsigned long long> g_creates{0};      // CreateFeature seen
std::atomic<unsigned long long> g_releases{0};     // R183: ReleaseFeature seen
// [R141o 2026-11-25] The game's own frame-generation contract, independent of fgmap/NRFrameFilter:
// the DLSS-G feature is NGX feature id 11. Declared at CreateFeature, "in use" while that handle
// evaluates. SignalAt=3 reads game_fg_active().
std::atomic<unsigned long long> g_game_fg_handle{0};
std::atomic<unsigned long long> g_game_fg_last_ms{0};
std::atomic<bool> g_game_fg_declared{false};
std::atomic<unsigned long long> g_unlatches{0};    // R180: latched handles freed
std::atomic<unsigned long long> g_relatches{0};    // R180: freed slots reused
std::atomic<unsigned long long> g_latch_refused{0};// R180: set full, handle dropped
// R180. The key's three states, and ABSENT is not the same as OFF.
//   -2  absent   AUTO: the detector runs, the repair does not, and the first
//                 overflow promotes the key to 1 for the next launch.
//    0  explicit OFF: the operator said no. Never promoted, never written.
//    1  ON       the repair is live.
// Same shape as DcompOverlay's -2/-1/0/1, for the same reason: a key nobody
// set and a key somebody set to zero are different facts and the second one
// has to be respected.
std::atomic<int> g_sf_path{-2};
std::atomic<bool> g_sf_promoted{false};
std::atomic<unsigned long long> g_cost_ns{0};      // total ns inside capture
std::atomic<unsigned long long> g_frames{0};

// ---- R106 state. IN THE ANONYMOUS NAMESPACE ON PURPOSE ----
// hook_evaluate is defined below and reads these, so they have to be declared
// above it. The first cut of this put them next to the public setters, which
// sit after the anonymous namespace closes - five undeclared-identifier
// errors, all of them ordering.
typedef void (*pf_mvec_hook)(void *, unsigned long long);
pf_mvec_hook g_mvec_hook_fn = nullptr;
pf_mvec_hook g_mvec_hook11_fn = nullptr;   // R232: (ID3D11DeviceContext*, ID3D11Resource*)
std::atomic<int> g_eval_copy_mode{0};
std::atomic<unsigned long long> g_eval_copies{0};
std::atomic<unsigned long long> g_eval_skips{0};
unsigned long long g_eval_last_frame = 0xFFFFFFFFFFFFFFFFull;
unsigned long long g_r376_last_frame = 0xFFFFFFFFFFFFFFFFull;   // R376: the depth twin of the line above

// The tracked feature. Streamline and the SDK both create several features in
// one process - super sampling, frame generation, reflex - and only one of
// them carries the parameter block we want. If we see a CreateFeature we learn
// which handle is which; if we never see one (we installed after creation) we
// fall back to accepting any handle and SAY SO in the log rather than
// pretending we filtered.
std::atomic<unsigned long long> g_sr_handle{0};
// ---- R300b / T1.10 MVEC COVERAGE (Dom; SceneHandleSet=1 only) ----
// Measured on Starfield (his run C): the game creates and releases DLSS features while running
// (creates=1..7). g_sr_handle is set at CREATE and never moved at RELEASE, so when the feature the game
// keeps evaluating is not the newest one created, every evaluate fails `h == g_sr_handle`: the table and
// the R106 copy freeze while evaluates climb (~600 frames per episode), and every frame in that window
// is sealed without vectors. The latch set already knew every live scene feature (R135); the outer test
// never asked it. With the key: take any LATCHED scene handle as well, count per handle, and re-point
// g_sr_handle at a live scene feature when its own is released. Key absent: none of this runs.
// D3D12 hook only, as in T1.19; the D3D11 hook keeps the single-handle test.
struct hstat
{
    std::atomic<unsigned long long> h{0}, evals{0}, taken{0}, copies{0};
    std::atomic<unsigned int> w{0}, hh{0};
    // [ARM-PRIME 2026-12-25] Feature id recorded at CreateFeature, in the
    // same bounded slot as this handle's counters.  0 = not recorded/unknown.
    std::atomic<unsigned int> id{0};
};
hstat g_hs[4];
// Totals of handles that were released, so a freed slot can be reused without losing what it measured.
std::atomic<unsigned long long> g_hs_ret_n{0}, g_hs_ret_evals{0}, g_hs_ret_taken{0}, g_hs_ret_copies{0};
void hs_release(unsigned long long hv)
{
    if (hv == 0ull) return;
    for (int i = 0; i < 4; ++i)
        if (g_hs[i].h.load(std::memory_order_relaxed) == hv)
        {
            g_hs_ret_n.fetch_add(1, std::memory_order_relaxed);
            g_hs_ret_evals.fetch_add(g_hs[i].evals.exchange(0ull, std::memory_order_relaxed), std::memory_order_relaxed);
            g_hs_ret_taken.fetch_add(g_hs[i].taken.exchange(0ull, std::memory_order_relaxed), std::memory_order_relaxed);
            g_hs_ret_copies.fetch_add(g_hs[i].copies.exchange(0ull, std::memory_order_relaxed), std::memory_order_relaxed);
            g_hs[i].w.store(0u, std::memory_order_relaxed);
            g_hs[i].hh.store(0u, std::memory_order_relaxed);
            g_hs[i].id.store(0u, std::memory_order_relaxed);
            g_hs[i].h.store(0ull, std::memory_order_relaxed);   // free LAST: hs_slot may claim it from here on
            return;
        }
}
int hs_slot(unsigned long long hv)
{
    if (hv == 0ull) return -1;
    for (int i = 0; i < 4; ++i)
    {
        unsigned long long cur = g_hs[i].h.load(std::memory_order_relaxed);
        if (cur == hv) return i;
        if (cur == 0ull)
        {
            unsigned long long z = 0ull;
            if (g_hs[i].h.compare_exchange_strong(z, hv, std::memory_order_relaxed) || z == hv) return i;
        }
    }
    return -1;                                    // a fifth distinct handle is not tracked, not an error
}

// [RR-SHADOW 2026-12-25] LMB creates BOTH a SuperSampling id=1 feature and a
// Ray Reconstruction id=13 feature; id=1 can be re-created periodically by the
// title while id=13 keeps owning the scene.  Both are scene features and both
// pass the R307 latch, but only id=13 is the scene's active contract owner in
// that case.  A publication carrying the id=1 handle was being seen as an
// owner-instance change (EPOCH LOST -> depth/MV withheld -> flicker until
// End).  While a latched id=13 feature has actually evaluated, id=1 evaluates
// are observed (note_scene_evaluate/R300b) but must NOT publish a table.
bool scene_feature_has_evaluated(unsigned int idv)
{
    for (int i = 0; i < 4; ++i)
        if (g_hs[i].h.load(std::memory_order_relaxed) != 0ull &&
            g_hs[i].id.load(std::memory_order_relaxed) == idv &&
            g_hs[i].evals.load(std::memory_order_relaxed) != 0ull)
            return true;
    return false;
}
std::atomic<bool> g_handle_known{false};

// [ARM-PRIME 2026-12-25] Observe-only active-scene-evaluate snapshot.  The
// writer publishes handle/id/frame then a release seq; readers copy the fields
// and retry if seq moved.  It never feeds capture, ownership, or NR/XFG.
std::atomic<unsigned long long> g_scene_eval_seq{0};
std::atomic<unsigned long long> g_scene_eval_handle{0};
std::atomic<unsigned long long> g_scene_eval_frame{0};
std::atomic<unsigned int> g_scene_eval_id{0};
void note_scene_evaluate(unsigned long long hv, unsigned int id)
{
    if (hv == 0ull) return;
    const unsigned long long seq = g_scene_eval_seq.load(std::memory_order_relaxed) + 1ull;
    g_scene_eval_handle.store(hv, std::memory_order_relaxed);
    g_scene_eval_frame.store(g_frames.load(std::memory_order_relaxed), std::memory_order_relaxed);
    g_scene_eval_id.store(id, std::memory_order_relaxed);
    g_scene_eval_seq.store(seq, std::memory_order_release);
}

// ---- R135: A SET OF SCENE FEATURES, NOT ONE ----
//
// The comment above says "only one of them carries the parameter block we
// want" and that turned out to be false. MEASURED on Cyberpunk 2077,
// 2026-09-15, one in-game toggle and nothing else changed:
//
//   Ray Reconstruction OFF -> [R134] id=1  | sr-handle=known
//                             eval-copies=7732 eval-skips=0    | copies=7105
//   Ray Reconstruction ON  -> [R134] id=13 | sr-handle=UNFILTERED
//                             eval-copies=0 eval-skips=4219    | copies=0
//
// With Ray Reconstruction on, this title creates NO SuperSampling feature at
// all. The latch below fired only on SuperSampling, so nothing was ever
// latched, every evaluate failed the handle test, and all 4219 of them were
// skipped - correctly, by a guard doing exactly what it was written to do.
// Depth kept crossing throughout, which is what made it read as "this title
// has no velocity buffer". Reported against 0.2.2 by the issue 15 reporter,
// who had reached the same zero on his own rig and reasonably blamed Calib.
//
// SO THE FIX IS THE INPUT SET, NOT THE RULE. Latch every id known to consume
// the SCENE's motion vectors; latch nothing else. Frame generation stays out
// by simply never being added - which matters, because it is the feature that
// caused the corruption this guard exists to prevent: measured on A Plague
// Tale, eval-copies=6002 against 3001 sealed frames, exactly 2:1, every frame
// getting the scene's vectors overwritten by frame generation's.
//
// FOUR SLOTS. If a title ever creates more scene features than that, the log
// says so and the set is full rather than silently wrong.
constexpr unsigned int SCENE_FEATURE_SLOTS = 4u;
std::atomic<unsigned long long> g_scene_handles[SCENE_FEATURE_SLOTS];
std::atomic<unsigned int> g_scene_handle_n{0};

// 13 IS A MEASUREMENT, NOT A HEADER CONSTANT. It is the id this title creates
// with Ray Reconstruction enabled, read off the [R134] line. It is written as
// a number on purpose: the SDK header available to this build does not name
// it, and inventing an enum name for a value nobody has verified is how the
// wrong feature gets latched. If a future SDK names it, replace the literal
// and keep this note.
constexpr unsigned int FEATURE_ID_RAY_RECONSTRUCTION = 13u;

// Is this an id whose evaluate carries the scene's motion vectors?
bool is_scene_feature(unsigned int idv)
{
    return idv == (unsigned int)NVSDK_NGX_Feature_SuperSampling ||
           idv == FEATURE_ID_RAY_RECONSTRUCTION;
}

// Latch, if it is not already in the set. Create is rare - a handful of calls
// per launch - so a linear scan is the right shape and no lock is needed.
// ---- R180: THE SET HAS TO FORGET, AND UNTIL NOW IT COULD NOT ----
//
// MEASURED on Starfield, 2026-09-20, operator's rig:
//
//   creates=1   eval-copies=0      eval-skips=0
//   creates=5   eval-copies=1157   eval-skips=49      <- copies freeze here
//   creates=12  eval-copies=1157   eval-skips=4937    <- and never resume
//
// SCENE_FEATURE_SLOTS is 4. This function was append-only: four handles went
// in, `n >= SCENE_FEATURE_SLOTS` refused the fifth SILENTLY, and from that
// frame on the live handle was never in the set. Every evaluate failed the
// test and was skipped - correctly, by a guard doing exactly what it was
// written to do, against a set that could no longer be updated.
//
// The title was not leaking: releases tracked creates (live=0 or 1 all run),
// so the four handles held here were all DEAD. We were comparing the live
// feature against four corpses.
//
// WHY IT DOES NOT HAPPEN ON EVERY RIG. If the allocator hands back an address
// already in the set, the early return above finds it and no slot is consumed.
// The reporter's machine survived 86 creates with 122 skips; this one died at
// the fifth. Same code, different allocator behaviour - which is why this read
// as title-specific for two days and is not.
//
// THE REPAIR IS TO FREE THE SLOT ON RELEASE, not to grow the array. A bigger
// array postpones the same failure and hides it behind a longer session.
void latch_scene_handle(unsigned long long hv)
{
    if (hv == 0ull) return;                       // 0 is the free marker
    const unsigned int n = g_scene_handle_n.load(std::memory_order_relaxed);
    for (unsigned int i = 0; i < n && i < SCENE_FEATURE_SLOTS; ++i)
        if (g_scene_handles[i].load(std::memory_order_relaxed) == hv) return;
    // R180. Reuse a slot a release has freed before considering the set full.
    // BEHIND THE KEY: with it off this loop finds nothing, because nothing ever
    // frees a slot, and the function behaves exactly as it did in 0.2.4.
    for (unsigned int i = 0; i < n && i < SCENE_FEATURE_SLOTS; ++i)
        if (g_scene_handles[i].load(std::memory_order_relaxed) == 0ull)
        {
            g_scene_handles[i].store(hv, std::memory_order_relaxed);
            g_relatches.fetch_add(1, std::memory_order_relaxed);
            return;
        }
    if (n >= SCENE_FEATURE_SLOTS) { g_latch_refused.fetch_add(1, std::memory_order_relaxed); return; }
    g_scene_handles[n].store(hv, std::memory_order_relaxed);
    // RELEASE, paired with the acquire in is_latched_scene_handle: the handle
    // has to be visible before the count that makes it readable. Writers are
    // the game's own CreateFeature path and are effectively serialised, so the
    // scan above needs nothing stronger.
    g_scene_handle_n.store(n + 1u, std::memory_order_release);
}

// The evaluate-side test. Replaces a single == against g_sr_handle.
bool is_latched_scene_handle(unsigned long long hv)
{
    if (hv == 0ull) return false;                 // R180: never match the free marker
    const unsigned int n = g_scene_handle_n.load(std::memory_order_acquire);
    for (unsigned int i = 0; i < n && i < SCENE_FEATURE_SLOTS; ++i)
        if (g_scene_handles[i].load(std::memory_order_relaxed) == hv) return true;
    return false;
}

// R180. Free the slot when the GAME releases the feature. Called from
// hook_release, on the game's own thread, before the real release runs.
//
// A slot is zeroed rather than compacted. Compacting would have to move a
// handle and shrink the count while is_latched_scene_handle may be walking the
// array, and the failure mode of that race is the bad one: a reader matching a
// stale entry and COPYING from a feature that has been released. Zeroing is a
// single 64-bit store, the reader rejects 0 explicitly, and a lost race costs
// one skipped evaluate - which the counters already report.
void unlatch_scene_handle(unsigned long long hv)
{
    if (g_sf_path.load(std::memory_order_relaxed) != 1) return;   // R180: gated
    if (hv == 0ull) return;
    const unsigned int n = g_scene_handle_n.load(std::memory_order_acquire);
    for (unsigned int i = 0; i < n && i < SCENE_FEATURE_SLOTS; ++i)
        if (g_scene_handles[i].load(std::memory_order_relaxed) == hv)
        {
            g_scene_handles[i].store(0ull, std::memory_order_relaxed);
            g_unlatches.fetch_add(1, std::memory_order_relaxed);
            return;
        }
}

// The create flags, latched at CreateFeature. They are a CREATE-time fact, so
// the evaluate path cannot be relied on to carry them - but it is tried there
// too, because Streamline builds its own block and may keep them in it.
std::atomic<unsigned int> g_flags{0};
std::atomic<bool> g_flags_known{false};

// Bit positions from NVSDK_NGX_DLSS_Feature_Flags in the pinned header:
// IsHDR 0, MVLowRes 1, MVJittered 2, DepthInverted 3, DoSharpening 5,
// AutoExposure 6, AlphaUpscaling 7.
void decode_flags(unsigned int fl, table &t)
{
    t.create_flags   = fl;
    t.is_hdr         = (fl >> 0) & 1u;
    t.mv_low_res     = (fl >> 1) & 1u;
    t.mv_jittered    = (fl >> 2) & 1u;
    t.depth_inverted = (fl >> 3) & 1u;
    t.auto_exposure  = (fl >> 6) & 1u;
}

// ---- THE PUBLISHED TABLE, as a seqlock ----
//
// Written on the game's render thread inside EvaluateFeature, read from
// finish-effects. A mutex here would be a wait on the render thread mid-frame,
// which is DEFECT E exactly, and DEFECT E cost 60 -> 49.8 fps. So: even
// sequence means stable, odd means a write is in progress, and the reader
// retries a bounded number of times and then gives up. A reader that gives up
// costs one frame of staleness. A writer that waits costs the game.
std::atomic<unsigned> g_seq{0};
table g_tbl{};
// [OWNER 2026-12-23] Serialises publications and owns the epoch/route record.
// This is held for one table copy on the game's render thread; it is never
// held across a GPU wait, a callback or a log consumer.  Readers use the
// bounded lock-free paths below.
std::mutex g_pub_cs;
mgpu::contract::owner_epoch g_owner_epoch{};
// [END-UNIFY 2026-12-27] Lock-free mirror of g_owner_epoch.reset_serial for
// providers polled every frame (Feeder's active gate). Only reset_contract_epoch
// advances it; it is the explicit operator fresh-arm boundary.
std::atomic<unsigned long long> g_owner_reset_serial{0ull};
std::atomic<unsigned> g_contract_fault{0u};
std::atomic<unsigned long long> g_contract_bind_epoch{0ull};

double g_qpc_to_ns = 0.0;

unsigned long long qpc()
{
    LARGE_INTEGER v;
    QueryPerformanceCounter(&v);
    return (unsigned long long)v.QuadPart;
}

void qpc_init()
{
    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);
    g_qpc_to_ns = (f.QuadPart != 0) ? (1000000000.0 / (double)f.QuadPart) : 0.0;
}

// ---- READING THE PARAMETER BLOCK ----
//
// Get() returns a result code per key. A key the game never set comes back
// failed, and that is INFORMATION - it is how we will find out that Streamline
// populates a different subset than the raw SDK path does. So every read sets
// a have-bit and nothing is defaulted silently.
inline bool ok(NVSDK_NGX_Result r)
{
#ifdef NVSDK_NGX_SUCCEED
    return NVSDK_NGX_SUCCEED(r) != 0;
#else
    return r == NVSDK_NGX_Result_Success;
#endif
}

bool get_res(const NVSDK_NGX_Parameter *p, const char *k, unsigned long long &out)
{
    ID3D12Resource *r = nullptr;
    if (ok(p->Get(k, &r)) && r != nullptr)
    {
        out = (unsigned long long)(uintptr_t)r;
        return true;
    }
    // R233. A value the game set as a D3D11 resource comes back failed through
    // the ID3D12Resource** overload - a different vtable slot. TR-10: every
    // resource read null on Rise (D3D11) while the scalars came through. The
    // D3D12 read above is unchanged; this runs only when it found nothing.
    ID3D11Resource *r11 = nullptr;
    if (ok(p->Get(k, &r11)) && r11 != nullptr)
    {
        out = (unsigned long long)(uintptr_t)r11;
        return true;
    }
    return false;
}

bool get_u(const NVSDK_NGX_Parameter *p, const char *k, unsigned int &out)
{
    unsigned int v = 0;
    if (!ok(p->Get(k, &v))) return false;
    out = v;
    return true;
}

bool get_f(const NVSDK_NGX_Parameter *p, const char *k, float &out)
{
    float v = 0.0f;
    if (!ok(p->Get(k, &v))) return false;
    out = v;
    return true;
}

// ---- [CAM 2026-11-29] READ-ONLY CAMERA PROBE ----
//
// WHY. The XeFG feed answers `projectionMatrix` with the identity, while the reference integration
// derives it from the title's near/far/fov. Before any code computes a matrix, one measurement has to
// exist: does this title's parameter block STATE those scalars, and do the five 4x4 matrices answer
// the pointer getter at all?
//
// WHAT IT DOES NOT DO - and this is the whole point:
//   * no write, and no handle is ever cached: every sample re-asks the block it was handed, so no
//     pointer from a previous frame is ever touched again (a replaced or released object is not a
//     risk this code can create);
//   * no lock, no wait, no COM call, no allocation, no GPU work: it runs on the thread that is
//     already inside the game's evaluate, which is where the parameters are valid;
//   * every dereference is inside SEH, and a pointer is only read after VirtualQuery says the span
//     is committed and readable AND its first qword points into a loaded module - the two checks the
//     upstream capture tool uses (学习报告 §3.5). A pointer that fails either is counted, never read.
//
// IT EXPIRES. Sampled every 10th capture, at most 200 samples, then one line and it is done for the
// process. A probe that cannot linger cannot leak into the frame path.
static std::atomic<unsigned> g_cam_cap[2];      // [0] = the game's scene (SR) block, [1] = its DLSS-G block
static std::atomic<unsigned> g_cam_sam[2];
static std::atomic<bool>     g_cam_done[2];

static bool cam_readable_span(const void *p, size_t n)
{
    if (p == nullptr) return false;
    MEMORY_BASIC_INFORMATION mbi{};
    if (VirtualQuery(p, &mbi, sizeof mbi) == 0) return false;
    if (mbi.State != MEM_COMMIT) return false;
    if ((mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) != 0) return false;
    const DWORD good = PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY |
                       PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
    if ((mbi.Protect & good) == 0) return false;
    const uintptr_t begin = (uintptr_t)p;
    const uintptr_t end = begin + n;
    const uintptr_t region_end = (uintptr_t)mbi.BaseAddress + mbi.RegionSize;
    return end >= begin && end <= region_end;
}

static bool cam_in_loaded_module(const void *p)
{
    if (p == nullptr) return false;
    HMODULE hm = nullptr;
    return GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                  GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                              reinterpret_cast<LPCWSTR>(p), &hm) != 0 && hm != nullptr;
}

static bool cam_copy16(const float *src, float out[16])
{
    __try { memcpy(out, src, 16u * sizeof(float)); return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

static bool cam_finite16(const float *m)
{
    for (int i = 0; i < 16; ++i)
        if (!(m[i] == m[i]) || m[i] > 1.0e30f || m[i] < -1.0e30f) return false;
    return true;
}

static void cam_probe(const NVSDK_NGX_Parameter *p, bool from_fg)
{
    const unsigned sx = from_fg ? 1u : 0u;
    if (p == nullptr || g_cam_done[sx].load(std::memory_order_relaxed)) return;
    const unsigned n = g_cam_cap[sx].fetch_add(1u, std::memory_order_relaxed) + 1u;
    if ((n % 10u) != 0u) return;                       // 1 in 10, so the cost is amortised away
    const unsigned s = g_cam_sam[sx].fetch_add(1u, std::memory_order_relaxed) + 1u;
    if (s > 200u) { g_cam_done[sx].store(true, std::memory_order_relaxed); return; }

    // ---- the four lens scalars, under the same two prefixes our own writer uses ----
    static const char *const LENS[4] = { "CameraNear", "CameraFar", "CameraFOV", "CameraAspectRatio" };
    float lens[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
    unsigned lens_hits = 0u;
    for (int i = 0; i < 4; ++i)
    {
        char k[64];
        float v = 0.0f;
        snprintf(k, sizeof k, "DLSSG.%s", LENS[i]);
        if (get_f(p, k, v)) { lens[i] = v; ++lens_hits; continue; }
        snprintf(k, sizeof k, "%s", LENS[i]);
        if (get_f(p, k, v)) { lens[i] = v; ++lens_hits; }
    }

    // ---- the five matrices: pointer getter only, validated, never trusted ----
    static const char *const MAT[5] = { "CameraViewToClip", "ClipToCameraView", "ClipToLensClip",
                                        "ClipToPrevClip", "PrevClipToClip" };
    unsigned ptr_ok = 0u, readable = 0u, module_ok = 0u, copy_fault = 0u, not_finite = 0u, finite = 0u;
    bool have_row3 = false;
    float row3[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
    for (int i = 0; i < 5; ++i)
    {
        char k[64];
        snprintf(k, sizeof k, "DLSSG.%s", MAT[i]);
        void *raw = nullptr;
        if (!ok(p->Get(k, &raw)) || raw == nullptr) continue;
        ++ptr_ok;
        if (!cam_readable_span(raw, 16u * sizeof(float))) continue;
        ++readable;
        // INFORMATIONAL, NOT A GATE. Measured 10:43: this check was coded as a `continue`, and a float[16]
        // whose first qword is two floats (not a module address) therefore never got copied - `finite 0/5`
        // was the probe's own bug, not a missing matrix. The module test is meaningful for OBJECT pointers;
        // for a matrix it must only be recorded.
        if (cam_in_loaded_module(raw)) ++module_ok;
        float m[16];
        if (!cam_copy16(reinterpret_cast<const float *>(raw), m)) { ++copy_fault; continue; }
        if (!cam_finite16(m)) { ++not_finite; continue; }
        ++finite;
        if (i == 3) { row3[0] = m[12]; row3[1] = m[13]; row3[2] = m[14]; row3[3] = m[15]; have_row3 = true; }
    }

    // ---- the four camera basis vectors, which is what a VIEW matrix is built from ----
    // The guide states viewMatrix and projectionMatrix as "row-major, WITHOUT applied jitter" and says
    // nothing else, so the only way to fill them is the way the reference integration does: the view
    // comes from the title's own basis + position, the projection from near/far/vfov/aspect. This reads
    // the twelve floats that branch needs; if they are absent, a view matrix cannot be built at all.
    static const char *const BASIS[4] = { "CameraPos", "CameraUp", "CameraRight", "CameraFwd" };
    static const char *const AXIS[3] = { "X", "Y", "Z" };
    float basis[4][3] = {};
    unsigned basis_f = 0u;
    for (int b = 0; b < 4; ++b)
        for (int a = 0; a < 3; ++a)
        {
            char k[64];
            snprintf(k, sizeof k, "DLSSG.%s%s", BASIS[b], AXIS[a]);
            float v = 0.0f;
            if (get_f(p, k, v)) { basis[b][a] = v; ++basis_f; }
        }

    // Five lines per source per process, not one per frame: sample 1 and every 50th after it.
    if (!(s == 1u || (s % 50u) == 0u)) return;
    char r3[120];
    if (have_row3)
        snprintf(r3, sizeof r3, "%.5f %.5f %.5f %.5f", (double)row3[0], (double)row3[1], (double)row3[2], (double)row3[3]);
    else
        snprintf(r3, sizeof r3, "not read");
    char l[900];
    snprintf(l, sizeof l, "[MGPU][CAM] probe src=%s %u/200 (READ-ONLY, no handle kept): lens %u/4 %s[%g %g %g %g] | "
             "basis %u/12 pos=(%g %g %g) up=(%g %g %g) right=(%g %g %g) fwd=(%g %g %g) | matrices: ptr %u/5, "
             "readable %u/5, SEH fault %u/5, not finite %u/5, usable %u/5 | clipToPrevClip row 3 = %s. A lens count "
             "below 4 on src=FG means no projection matrix can be derived; a basis count below 12 means no VIEW "
             "matrix can be built, because a view is made from those vectors and nothing else states them.",
             from_fg ? "FG(dlssg)" : "SR(scene)", s, lens_hits, (lens_hits == 4u) ? "OK" : "(partial)",
             (double)lens[0], (double)lens[1], (double)lens[2], (double)lens[3],
             basis_f,
             (double)basis[0][0], (double)basis[0][1], (double)basis[0][2],
             (double)basis[1][0], (double)basis[1][1], (double)basis[1][2],
             (double)basis[2][0], (double)basis[2][1], (double)basis[2][2],
             (double)basis[3][0], (double)basis[3][1], (double)basis[3][2],
             ptr_ok, readable, copy_fault, not_finite, finite, r3);
    mgpu::diag::info(l);
}

// ---- [CAM 2026-11-29] the DLSS-G camera statement, published for the feed ----
//
// COST. Sixteen string-keyed gets, once per evaluate of the game's frame generator (20-40 a second),
// which is a rounding error next to the forty-odd gets this file already does per scene evaluate.
// No lock, no allocation, no wait: a seqlock publish, the same shape `read(table&)` uses.
static std::atomic<unsigned> g_cam_seq{0u};
static cam g_cam_pub{};
// [M2 2026-12-05] the second camera provider's own seqlock. Kept apart from the DLSS-G one on
// purpose: two writers on one seqlock can tear, and a try-lock on the game's evaluate path is a
// worse trade than one more 200-byte publish slot.
static std::atomic<unsigned> g_camx_seq{0u};
static cam g_camx_pub{};
static std::mutex g_camx_write;

static void cam_publish(const NVSDK_NGX_Parameter *p)
{
    if (p == nullptr) return;
    cam c{};
    c.evals = g_evals.load(std::memory_order_relaxed);

    static const char *const LENS[4] = { "CameraNear", "CameraFar", "CameraFOV", "CameraAspectRatio" };
    float lv[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
    unsigned lh = 0u, lh_bare = 0u;
    // [CAM 2026-11-29 12:0x] ONE-SHOT KEY-SHAPE DIAGNOSTIC. The A3 run published basis 12/12 but
    // lens 0/4 while the probe (which falls back to the BARE key names) read 4/4 on the same
    // evaluates - so the block carried the lens values under names the feed never asks for, and the
    // projection went out as identity without a word. This counts the bare form too, once, so the
    // next run cannot leave that question open. Only the first publish pays for it.
    static bool keys_said = false;
    for (int i = 0; i < 4; ++i)
    {
        char k[64];
        float v = 0.0f;
        snprintf(k, sizeof k, "DLSSG.%s", LENS[i]);
        if (get_f(p, k, v)) { lv[i] = v; ++lh; }
        else if (!keys_said)
        {
            snprintf(k, sizeof k, "%s", LENS[i]);
            float vb = 0.0f;
            if (get_f(p, k, vb)) ++lh_bare;
        }
    }
    c.near_v = lv[0]; c.far_v = lv[1]; c.vfov = lv[2]; c.aspect = lv[3];
    c.lens_ok = (lh == 4u);

    static const char *const BASIS[4] = { "CameraPos", "CameraUp", "CameraRight", "CameraFwd" };
    static const char *const AXIS[3] = { "X", "Y", "Z" };
    float *dst[4] = { c.pos, c.up, c.right, c.fwd };
    unsigned bh = 0u, bh_bare = 0u;
    for (int v = 0; v < 4; ++v)
        for (int a = 0; a < 3; ++a)
        {
            char k[64];
            float x = 0.0f;
            snprintf(k, sizeof k, "DLSSG.%s%s", BASIS[v], AXIS[a]);
            if (get_f(p, k, x)) { dst[v][a] = x; ++bh; }
            else if (!keys_said)
            {
                snprintf(k, sizeof k, "%s%s", BASIS[v], AXIS[a]);
                float xb = 0.0f;
                if (get_f(p, k, xb)) ++bh_bare;
            }
        }
    c.basis_ok = (bh == 12u);
    // [CAM 2026-11-29 12:5x] THE TITLE'S OWN VIEW->CLIP, for a one-shot cross-check of the derived
    // projection (it lives in the same block the probe already reads 5/5 of). Log-only, never fed.
    {
        void *raw = nullptr;
        char k2[64];
        snprintf(k2, sizeof k2, "DLSSG.CameraViewToClip");
        if (ok(p->Get(k2, &raw)) && raw != nullptr && cam_readable_span(raw, 16u * sizeof(float)))
            if (cam_copy16(reinterpret_cast<const float *>(raw), c.view_to_clip) && cam_finite16(c.view_to_clip))
                c.v2c_ok = true;
    }
    // [HUD 2026-11-29 14:5x] the HUD-less colour, published per evaluate like the camera. Read every publish
    // (one Get + one GetDesc) so a title that swaps or drops it is followed, never cached.
    {
        void *hl = nullptr;
        c.hudless = nullptr; c.hl_w = 0u; c.hl_h = 0u; c.hl_fmt = 0u;
        if (ok(p->Get("DLSSG.HUDLess", &hl)) && hl != nullptr)
        {
            c.hudless = hl;
            __try
            {
                const D3D12_RESOURCE_DESC q = reinterpret_cast<ID3D12Resource *>(hl)->GetDesc();
                c.hl_w = (unsigned)q.Width; c.hl_h = (unsigned)q.Height; c.hl_fmt = (unsigned)q.Format;
            }
            __except (EXCEPTION_EXECUTE_HANDLER) { c.hl_w = c.hl_h = c.hl_fmt = 0u; }
        }
    }
    if (!keys_said)
    {
        keys_said = true;
        char lk[360];
        snprintf(lk, sizeof lk, "[MGPU][CAM] publish keys: lens prefixed %u/4, bare %u/4 -> lens_ok %u | "
                 "basis prefixed %u/12, bare %u/12 -> basis_ok %u. The feed reads the PREFIXED form only; "
                 "a bare-only block gives proj/view identity without a warning.",
                 lh, lh_bare, c.lens_ok ? 1u : 0u, bh, bh_bare, c.basis_ok ? 1u : 0u);
        mgpu::diag::info(lk);
    }

    // [HUD 2026-11-29 14:2x] THE HUD-LESS PROBE, REDONE AGAINST THE FOUR PITFALLS THE FIRST VERSION FELL INTO.
    //   (1) ONE-SHOT AT THE FIRST EVALUATE = a load/menu frame; the answer must come from gameplay, so this
    //       samples every 300 publishes (~10 s at 20-40/s) and prints each one.
    //   (2) NO POSITIVE CONTROL = a null pointer cannot be told from a broken call. Two keys that must exist
    //       on any functioning FG block (Depth, OutputReal) go through the SAME call path as controls.
    //   (3) THREE STATES, NOT TWO: get=0 (key absent) is a different answer from get=1 ptr=0 (present but
    //       null). The old line collapsed them.
    //   (4) SELF-INFLICTED NULL: this bridge's own FG writer (fg_gpu1.cpp) sets DLSSG.HUDLess/UI/UIAlpha to
    //       nullptr before it evaluates. If this ever reads a block the bridge wrote, it reads our own null,
    //       so the block pointer is printed and the code path matters.
    static unsigned hud_n = 0u;
    if ((++hud_n % 300u) == 1u)
    {
        void *hl = nullptr, *ui = nullptr, *cd = nullptr, *co = nullptr;
        const bool hl_got = ok(p->Get("DLSSG.HUDLess", &hl));
        const bool ui_got = ok(p->Get("DLSSG.UI", &ui));
        const bool cd_got = ok(p->Get("DLSSG.Depth", &cd));
        const bool co_got = ok(p->Get("DLSSG.OutputReal", &co));
        // [HUD 2026-11-29 14:4x] THE ONE GATE THE GUIDE PUTS ON HUD-LESS: "same texture format and colour
        // space as the back buffer" (and the same size). A handle that is the wrong size or format is not
        // usable, so the desc is read here, guarded - a diagnostic must not be able to crash the game, and a
        // wrong pointer type is exactly what an unguarded vtable call punishes.
        unsigned hw = 0u, hh = 0u, hf = 0u; bool hd_ok = false;
        if (hl_got && hl != nullptr)
        {
            __try
            {
                const D3D12_RESOURCE_DESC q = reinterpret_cast<ID3D12Resource *>(hl)->GetDesc();
                hw = (unsigned)q.Width; hh = (unsigned)q.Height; hf = (unsigned)q.Format; hd_ok = true;
            }
            __except (EXCEPTION_EXECUTE_HANDLER) { hd_ok = false; }
        }
        char lh2[520];
        snprintf(lh2, sizeof lh2, "[MGPU][CAM] hudless probe #%u block=%p: HUDLess get=%d ptr=%p desc=%s%ux%u fmt %u | "
                 "UI get=%d ptr=%p | control Depth get=%d ptr=%p, OutputReal get=%d ptr=%p. get=0 = key absent, "
                 "ptr=0 = present-but-null; a null control means THIS CALL is broken, not that the title states nothing.",
                 hud_n, (const void *)p, hl_got ? 1 : 0, hl, hd_ok ? "" : "(unreadable) ",
                 hw, hh, hf, ui_got ? 1 : 0, ui,
                 cd_got ? 1 : 0, cd, co_got ? 1 : 0, co);
        mgpu::diag::info(lh2);
    }

    g_cam_seq.fetch_add(1u, std::memory_order_release);
    std::atomic_thread_fence(std::memory_order_release);
    c.src = 1u;   // [M2] a DLSS-G block camera, for the source line and the consumer's priority
    g_cam_pub = c;
    std::atomic_thread_fence(std::memory_order_release);
    g_cam_seq.fetch_add(1u, std::memory_order_release);
}

// read_camera is defined OUTSIDE this anonymous namespace (it is public); see the note there.

// ---- [OWNER 2026-12-23] ONE PUBLICATION, ONE FRAME ACCOUNT ----
//
// The old store_table() merged missing keys from a previous table with the
// same `frame` stamp.  That was the field-level fallback at the table itself:
// an NGX evaluate without MVEC inherited the FFX route's MVEC, or an FFX
// publication inherited the scene probe's depth.  [R139b] then called the
// result "one table" even though its fields came from two dispatches.
//
// There is now no cross-publication merge.  A provider hands over exactly the
// fields it read from ITS declaration; absent stays absent.  Before storage
// the epoch rule decides whether that publication is allowed at all.  If a
// later publisher belongs to another owner, another feature/context or another
// geometry, the epoch is marked lost and both requests are rejected until an
// explicit new epoch - never blended with the previous owner's fields.
static void stamp_field(table &t, table_field f, unsigned key_bit)
{
    if ((t.have & key_bit) == 0u) return;
    field_provenance &p = t.field[f];
    p.origin = t.src;
    p.evidence = t.evidence;
    p.present = 1u;
    p.reserved = 0u;
    p.epoch = t.epoch;
    p.frame = t.frame;
    p.commit = t.commit;
}

static void fill_field_provenance(table &t)
{
    for (unsigned i = 0; i < TF_COUNT; ++i) t.field[i] = field_provenance{};
    stamp_field(t, TF_COLOR, KEY_COLOR);
    stamp_field(t, TF_DEPTH, KEY_DEPTH);
    stamp_field(t, TF_MVEC, KEY_MVEC);
    stamp_field(t, TF_OUTPUT, KEY_OUTPUT);
    stamp_field(t, TF_MV_SCALE, KEY_MV_SCALE);
    stamp_field(t, TF_JITTER, KEY_JITTER);
    stamp_field(t, TF_RESET, KEY_RESET);
    stamp_field(t, TF_FLAGS, KEY_FLAGS);
    stamp_field(t, TF_REACTIVE, KEY_REACTIVE);
    stamp_field(t, TF_TRANSPARENCY, KEY_TRANSPARENCY);
}

// Caller holds g_pub_cs.  The ticket is assigned here, only to an accepted
// publication; rejected attempts never advance table_writes(), so R825's
// freshness edge cannot fire on a discarded source.
static void store_table_locked(table &t)
{
    t.commit = g_table_writes.load(std::memory_order_relaxed) + 1ull;
    fill_field_provenance(t);
    // Odd sequence while the fields are in flux.
    g_seq.fetch_add(1u, std::memory_order_release);
    std::atomic_thread_fence(std::memory_order_release);
    g_tbl = t;
    std::atomic_thread_fence(std::memory_order_release);
    g_seq.fetch_add(1u, std::memory_order_release);
    g_table_writes.fetch_add(1ull, std::memory_order_release);
}

// Epoch invalidation writes an explicit empty snapshot (no fields, no owner,
// but the new epoch and a fresh publication ticket).  Consumers therefore
// cannot keep reading an old accepted table after an owner loss or an explicit
// epoch boundary; this is the 2RadeonNR epoch/token invalidation rule applied
// to the existing single table instead of adding another queue.
static void invalidate_table_locked(unsigned epoch)
{
    table tomb{};
    tomb.epoch = epoch;
    tomb.frame = g_frames.load(std::memory_order_relaxed);
    tomb.evals = g_evals.load(std::memory_order_relaxed);
    tomb.src = 0u;
    tomb.evidence = 0u;
    store_table_locked(tomb);
}

static bool commit_table_locked(table &t, unsigned char src, unsigned char evidence)
{
    const mgpu::contract::owner_epoch before = g_owner_epoch;
    const unsigned rw = (t.have & KEY_RENDER_EXT) != 0u ? t.render_w : 0u;
    const unsigned rh = (t.have & KEY_RENDER_EXT) != 0u ? t.render_h : 0u;
    const unsigned dw = (t.have & KEY_DISPLAY_EXT) != 0u ? t.display_w : 0u;
    const unsigned dh = (t.have & KEY_DISPLAY_EXT) != 0u ? t.display_h : 0u;
    // The unified owner ledger is the contract guide path; it needs the
    // declared-depth adapter enabled (DepthContract=1 or DepthSource=1/4).
    // With no such adapter the run is an explicit legacy configuration and
    // keeps its old table/fallback behaviour rather than binding an owner and
    // silently withholding every guide.  This is config opt-in, not a title
    // or hash branch.
    const bool declared_guide = evidence == 1u && mgpu::contract::is_guide_owner_family(src);
    // Match the adapter to the API that actually publishes this table: an NGX
    // table needs the DLSS/NGX declared-depth adapter, while FFX/FSR2 chain/
    // legacy FSR2 need the FSR declared-depth adapter.  DepthContract=1 turns
    // both on.  A mismatched half-configured legacy run must not bind an owner
    // whose depth would never be copied.
    // [FEEDER 2026-12-24] src=8 is a synthetic guide provider, not a game call:
    // it declares depth through depthsrc::on_declared_external, so either strict
    // declared-depth route (DepthContract=1 turns both on) is enough.  All
    // existing sources keep their exact old mapping.
    const bool depth_adapter_on = (src == 1u)
        ? mgpu::depthsrc::wants_dlss()
        : (src == mgpu::contract::SRC_FEEDER
               ? (mgpu::depthsrc::wants_dlss() || mgpu::depthsrc::wants_fsr())
               : mgpu::depthsrc::wants_fsr());
    unsigned char offer_src = src;
    unsigned char offer_evidence = evidence;
    if (declared_guide && !depth_adapter_on)
    {
        static unsigned long long said_legacy_epoch = 0ull;
        if (said_legacy_epoch != g_owner_epoch.epoch)
        {
            said_legacy_epoch = g_owner_epoch.epoch;
            mgpu::diag::info("[MGPU][OWNER] guide ledger stays legacy: DepthContract/DepthSource declared-depth "
                             "adapter is not enabled in this configuration; no owner is bound and the existing "
                             "non-contract routes are left unchanged.");
        }
        offer_src = 0u;
        offer_evidence = 0u;
    }
    const mgpu::contract::offer_decision d = mgpu::contract::offer_publication(
        g_owner_epoch, offer_src, offer_evidence, t.owner_instance, rw, rh, dw, dh);
    if (!d.accepted)
    {
        static unsigned long long said_late_epoch = 0ull;
        static unsigned long long said_non_owner_epoch = 0ull;
        if (d.result == mgpu::contract::offer_result::rejected_late_contract)
        {
            if (said_late_epoch != g_owner_epoch.epoch)
            {
                said_late_epoch = g_owner_epoch.epoch;
                char l[420];
                snprintf(l, sizeof l,
                         "[MGPU][OWNER] LATE CONTRACT REFUSED epoch=%llu src=%u instance=0x%llx: "
                         "this epoch was already locked to the no-contract route. Explicit restart "
                         "required; the table stays on the no-contract route, no mid-stream switch.",
                         g_owner_epoch.epoch, (unsigned)src, (unsigned long long)t.owner_instance);
                mgpu::diag::warn(l);
            }
        }
        else if (d.result == mgpu::contract::offer_result::rejected_nonowner_while_bound)
        {
            if (said_non_owner_epoch != g_owner_epoch.epoch)
            {
                said_non_owner_epoch = g_owner_epoch.epoch;
                char l[420];
                snprintf(l, sizeof l,
                         "[MGPU][OWNER] NON-OWNER PUBLICATION REFUSED epoch=%llu owner=%u src=%u: "
                         "one declared owner already owns this epoch; a description/identity source "
                         "cannot overwrite its table.", g_owner_epoch.epoch,
                         (unsigned)g_owner_epoch.src, (unsigned)src);
                mgpu::diag::info(l);
            }
        }
        if (d.became_lost)
        {
            char l[520];
            snprintf(l, sizeof l,
                     "[MGPU][OWNER] EPOCH LOST epoch=%llu old_owner=%u new_src=%u old_instance=0x%llx "
                     "new_instance=0x%llx old_geometry=%ux%u/%ux%u new_geometry=%ux%u/%ux%u reason=%s. "
                     "No automatic source switch; depth+MV stay absent until explicit restart/new epoch.",
                     g_owner_epoch.epoch, (unsigned)before.src, (unsigned)src,
                     (unsigned long long)before.instance, (unsigned long long)t.owner_instance,
                     before.render_w, before.render_h, before.display_w, before.display_h,
                     rw, rh, dw, dh, mgpu::contract::offer_result_name(d.result));
            mgpu::diag::warn(l);
            // Old fields/handles must not remain visible to R103, R825 or any
            // optional-field reader after the epoch is closed.
            invalidate_table_locked(static_cast<unsigned>(g_owner_epoch.epoch));
        }
        return false;
    }
    if (d.newly_bound)
    {
        g_contract_bind_epoch.store(g_owner_epoch.epoch, std::memory_order_release);
        char l[420];
        snprintf(l, sizeof l,
                 "[MGPU][OWNER] BOUND epoch=%llu owner=%u instance=0x%llx geometry=%ux%u/%ux%u. "
                 "This owner alone may publish the contract table in this epoch.",
                 g_owner_epoch.epoch, (unsigned)g_owner_epoch.src,
                 (unsigned long long)g_owner_epoch.instance,
                 g_owner_epoch.render_w, g_owner_epoch.render_h,
                 g_owner_epoch.display_w, g_owner_epoch.display_h);
        mgpu::diag::info(l);
    }

    // Fault injection is applied before storage, after the owner accepted the
    // descriptor.  Omitting the key from the stored table is the injected
    // failure; no fallback field is supplied here.
    const unsigned fault = g_contract_fault.load(std::memory_order_relaxed);
    if (fault != 0u)
    {
        if ((fault & 1u) != 0u) { t.have &= ~KEY_DEPTH; t.depth = 0ull; }
        if ((fault & 2u) != 0u) { t.have &= ~KEY_MVEC; t.mvec = 0ull; }
    }

    t.src = src;
    t.evidence = evidence;
    t.epoch = static_cast<unsigned>(g_owner_epoch.epoch);
    store_table_locked(t);
    return true;
}

bool capture(const NVSDK_NGX_Parameter *p, bool from_fg = false, unsigned long long owner_instance = 0ull)
{
    if (p == nullptr) return false;

    const unsigned long long t0 = qpc();

    table t{};
    t.frame = g_frames.load(std::memory_order_relaxed);
    t.evals = g_evals.load(std::memory_order_relaxed);
    t.owner_instance = owner_instance;

    if (get_res(p, K_COLOR,  t.color))  t.have |= KEY_COLOR;
    if (get_res(p, K_DEPTH,  t.depth))  t.have |= KEY_DEPTH;
    if (get_res(p, K_MVEC,   t.mvec))   t.have |= KEY_MVEC;
    if (get_res(p, K_OUTPUT, t.output)) t.have |= KEY_OUTPUT;

    if (get_f(p, K_MVSX, t.mv_scale_x) && get_f(p, K_MVSY, t.mv_scale_y))
        t.have |= KEY_MV_SCALE;
    if (get_f(p, K_JX, t.jitter_x) && get_f(p, K_JY, t.jitter_y))
        t.have |= KEY_JITTER;

    if (get_u(p, K_RESET, t.reset)) t.have |= KEY_RESET;

    // Flags: prefer this block if it carries them, else the value latched at
    // CreateFeature. Either way they are decoded from ONE word, so
    // depth_inverted and mv_low_res can never disagree with each other.
    unsigned int fl = 0;
    if (get_u(p, K_FLAGS, fl))
    {
        decode_flags(fl, t);
        t.have |= KEY_FLAGS;
        g_flags.store(fl, std::memory_order_relaxed);
        g_flags_known.store(true, std::memory_order_relaxed);
    }
    else if (g_flags_known.load(std::memory_order_relaxed))
    {
        decode_flags(g_flags.load(std::memory_order_relaxed), t);
        t.have |= KEY_FLAGS;
    }

    if (get_u(p, K_QUAL, t.perf_quality)) t.have |= KEY_QUALITY;

    if (get_u(p, K_DYN_MINW, t.dyn_min_w) && get_u(p, K_DYN_MINH, t.dyn_min_h) &&
        get_u(p, K_DYN_MAXW, t.dyn_max_w) && get_u(p, K_DYN_MAXH, t.dyn_max_h))
        t.have |= KEY_DYNAMIC;

    if (get_u(p, K_W,  t.render_w) && get_u(p, K_H,  t.render_h))
        t.have |= KEY_RENDER_EXT;
    if (get_u(p, K_OW, t.display_w) && get_u(p, K_OH, t.display_h))
        t.have |= KEY_DISPLAY_EXT;

    unsigned int sw = 0, sh = 0;
    if (get_u(p, K_SUB_W, sw) && get_u(p, K_SUB_H, sh))
    {
        t.sub_w = sw;
        t.sub_h = sh;
        get_u(p, K_CSX, t.color_x); get_u(p, K_CSY, t.color_y);
        get_u(p, K_DSX, t.depth_x); get_u(p, K_DSY, t.depth_y);
        get_u(p, K_MSX, t.mvec_x);  get_u(p, K_MSY, t.mvec_y);
        get_u(p, K_OSX, t.out_x);   get_u(p, K_OSY, t.out_y);
        t.have |= KEY_SUBRECTS;
    }

    // [DF-19] this table came from the game's NGX evaluate; store_table merges it with anything the
    // FFX route already published for this same frame instead of clearing those keys.
    //
    // [N1-c 2026-11-25] EXCEPT WHEN IT CAME FROM THE FRAME GENERATOR. Measured 22:17 (N1-b): the FSR route
    // published every frame (3566/3566), yet 5 of 29 [R139b] samples read `declared mvec=0x0 src=ngx` while the
    // lane's last copy was still the contract's handle. The merge above only fires when the frame stamp is
    // identical, and the frame generator's evaluate lands on a different stamp often enough to clear the key.
    // Its block is not a scene table (22:17 [R101] read have=0x100, every resource zero), so it is read and
    // counted but never published. The counters keep counting it: [R381]'s fg_captures and scene_nonfg depend
    // on the increment below, not on this store.
    t.src = 1u;
    // [PUB 2026-12-11] THE NGX ROUTE WRITES store_table DIRECTLY, so the default that publish_external
    // fills in does not reach it. This is the game's own evaluate - a declaration - and game_contract_seen()
    // now asks for exactly that (evidence 1); leaving it 0 would read every NGX title as having no contract.
    t.evidence = 1u;
    bool stored = false;
    if (!from_fg)
    {
        std::lock_guard<std::mutex> lock(g_pub_cs);
        stored = commit_table_locked(t, 1u, 1u);
    }

    // R283: which thread evaluates the game's scene. One thread-id read and
    // one load per capture; the stores run only when the thread changes.
    // The count below is relaxed, so this is no ordering promise; own_reflex
    // reads the threads a settle (5 s) after the first capture, or every 30
    // frames, never in the same instant.
    {
        const unsigned long tid = (unsigned long)GetCurrentThreadId();
        const unsigned long was = g_eval_tid_last.load(std::memory_order_relaxed);
        if (tid != was)
        {
            if (was == 0ul) g_eval_tid_first.store(tid, std::memory_order_relaxed);
            else g_eval_tid_changes.fetch_add(1u, std::memory_order_relaxed);
            g_eval_tid_last.store(tid, std::memory_order_release);
        }
    }

    // A publication refused by the owner rule is not a scene capture.  FFX's
    // scene_caps() yield gate must not treat a rejected competing writer as a
    // new declaration and stand down forever.  FG reads still count in both
    // buckets, so their difference stays zero.
    if (stored || from_fg) g_captures.fetch_add(1, std::memory_order_relaxed);
    if (from_fg) g_fg_captures.fetch_add(1ull, std::memory_order_relaxed);   // [N1-b] after g_captures, so fg <= captures always
    g_cost_ns.fetch_add((unsigned long long)((double)(qpc() - t0) * g_qpc_to_ns),
                        std::memory_order_relaxed);
    return stored || from_fg;
}

// ---- D2.0 NR STEP ONE: WHAT EACH EVALUATE SAYS, FOR THE FRAME-GEN MAP ----
//
// NRFrameFilter=1 only (fg_map.hpp). The same public names capture() reads,
// for EVERY feature that evaluates - the frame-gen feature (id 11) included,
// which the copy below skips on purpose (R135). Reads only: nothing published
// into g_tbl, nothing copied, the evaluate itself untouched.
void fgmap_tap(const NVSDK_NGX_Handle *h, const NVSDK_NGX_Parameter *p)
{
    if (p == nullptr) return;
    mgpu::fgmap::eval_rec r{};
    const unsigned long long hv = (unsigned long long)(uintptr_t)h;
    r.scene = g_handle_known.load(std::memory_order_relaxed) && is_latched_scene_handle(hv);
    if (get_res(p, K_COLOR,  r.color))  r.have |= 1u;
    if (get_res(p, K_DEPTH,  r.depth))  r.have |= 2u;
    if (get_res(p, K_MVEC,   r.mvec))   r.have |= 4u;
    if (get_res(p, K_OUTPUT, r.output)) r.have |= 8u;
    if (get_f(p, K_MVSX, r.mv_scale_x) && get_f(p, K_MVSY, r.mv_scale_y)) r.have |= 16u;
    if (get_f(p, K_JX, r.jitter_x) && get_f(p, K_JY, r.jitter_y)) r.have |= 32u;
    if (get_u(p, K_RESET, r.reset)) r.have |= 64u;
    if (!r.scene)
    {
        // Frame generation's own names, every one from nvsdk_ngx_defs_dlssg.h
        // at the pin (a moved name is a compile error, R101a's rule).
        if (get_res(p, NVSDK_NGX_DLSSG_Parameter_Backbuffer,         r.g_backbuffer)) r.g_have |= 1u << 0;
        if (get_res(p, NVSDK_NGX_DLSSG_Parameter_MVecs,              r.g_mvecs))      r.g_have |= 1u << 1;
        if (get_res(p, NVSDK_NGX_DLSSG_Parameter_Depth,              r.g_depth))      r.g_have |= 1u << 2;
        if (get_res(p, NVSDK_NGX_DLSSG_Parameter_HUDLess,            r.g_hudless))    r.g_have |= 1u << 3;
        if (get_res(p, NVSDK_NGX_DLSSG_Parameter_OutputInterpolated, r.g_out_interp)) r.g_have |= 1u << 4;
        if (get_res(p, NVSDK_NGX_DLSSG_Parameter_OutputReal,         r.g_out_real))   r.g_have |= 1u << 5;
        if (get_f(p, NVSDK_NGX_DLSSG_Parameter_MvecScaleX, r.g_mv_scale_x) &&
            get_f(p, NVSDK_NGX_DLSSG_Parameter_MvecScaleY, r.g_mv_scale_y))           r.g_have |= 1u << 6;
        if (get_u(p, NVSDK_NGX_DLSSG_Parameter_Reset,                r.g_reset))      r.g_have |= 1u << 7;
        if (get_u(p, NVSDK_NGX_DLSSG_Parameter_CameraMotionIncluded, r.g_cam_motion)) r.g_have |= 1u << 8;
        if (get_u(p, NVSDK_NGX_DLSSG_Parameter_MvecJittered,         r.g_mv_jittered)) r.g_have |= 1u << 9;
        if (get_u(p, NVSDK_NGX_DLSSG_Parameter_MultiFrameCount,      r.g_mf_count))   r.g_have |= 1u << 10;
        if (get_u(p, NVSDK_NGX_DLSSG_Parameter_MultiFrameIndex,      r.g_mf_index))   r.g_have |= 1u << 11;
        if (get_u(p, NVSDK_NGX_DLSSG_Parameter_NotRenderingGameFrames, r.g_not_rendering)) r.g_have |= 1u << 12;
        {
            unsigned long long id = 0;
            if (ok(p->Get(NVSDK_NGX_DLSSG_Parameter_BackbufferFrameID, &id)))
            { r.g_bb_frame_id = id; r.g_have |= 1u << 13; }
        }
        if (get_u(p, NVSDK_NGX_DLSSG_Parameter_MVecsSubrectWidth,  r.g_mv_sub_w) &&
            get_u(p, NVSDK_NGX_DLSSG_Parameter_MVecsSubrectHeight, r.g_mv_sub_h))     r.g_have |= 1u << 14;
        {
            // "Float4x4 as void*" (the header): a pointer to 16 floats the
            // caller owns for this call. Copied, never kept.
            void *m = nullptr;
            if (ok(p->Get(NVSDK_NGX_DLSSG_Parameter_ClipToPrevClip, &m)) && m != nullptr)
            {
                memcpy(r.g_clip_to_prev, m, sizeof r.g_clip_to_prev);
                r.g_have |= 1u << 15;
            }
        }
    }
    mgpu::fgmap::on_evaluate(hv, r);
}

// R121. ngx_module() (the simple GetModuleHandle lookup kept below) is used by
// the capture callbacks as a last-resort original-function lookup.
HMODULE ngx_module();

// ---- THE HOOKS ----

NVSDK_NGX_Result NVSDK_CONV hook_evaluate(ID3D12GraphicsCommandList *cl,
                                          const NVSDK_NGX_Handle *h,
                                          const NVSDK_NGX_Parameter *p,
                                          void *cb)
{
    g_evals.fetch_add(1, std::memory_order_relaxed);

    // [R141o] the game's DLSS-G feature: one atomic compare, no lock.
    const bool is_fg = (h != nullptr &&
                        (unsigned long long)(uintptr_t)h == g_game_fg_handle.load(std::memory_order_relaxed));
    if (is_fg) g_game_fg_last_ms.store(GetTickCount64(), std::memory_order_relaxed);

    // [CAM 2026-11-29] HERE, NOT IN capture(). Measured 10:38: `capture()` is filtered to the SR handle
    // once it is known (the r307 test below), so 547 of 2061 evaluates - all of them the game's frame
    // generator - never reached it, and a probe placed inside it can never see the DLSS-G block. This
    // runs on every evaluate of either feature, and it is the only place that sees both.
    cam_probe(p, is_fg);

    // [CAM 2026-11-29] the camera statement itself, from the DLSS-G evaluate only, on every one of
    // them (the sampled probe above is a diagnostic and expires; this is the data the feed consumes).
    if (is_fg) cam_publish(p);

    // D2.0 NR step one. Off: one load.
    if (mgpu::fgmap::on()) fgmap_tap(h, p);

    const int m = g_mode.load(std::memory_order_relaxed);
    if (m != 0)
    {
        // Filter to the super-sampling feature IF we were present for its
        // creation. If we were not, take everything - a table from the wrong
        // feature is visible in the diff against Dragon Sword, whereas taking
        // nothing teaches us nothing at all.
        bool take = true;
        // R300b (SceneHandleSet=1 only): count per handle, and accept any LATCHED scene handle as well as the
        // newest. Key absent: hsi stays -1 and the test below is the live one.
        const bool r307_on = mgpu::t119::scene_handle_set();
        const unsigned long long hvv = (unsigned long long)(uintptr_t)h;
        int hsi = -1;
        if (r307_on) { hsi = hs_slot(hvv); if (hsi >= 0) g_hs[hsi].evals.fetch_add(1, std::memory_order_relaxed); }
        // [ARM-PRIME 2026-12-25] Observe the active scene feature even when
        // capture/owner publication is refused.  No choice consumes this; it
        // only feeds the new [FEAT] window diagnostics from the bridge thread.
        if (r307_on)
        {
            const unsigned int fid = (hsi >= 0) ? g_hs[hsi].id.load(std::memory_order_relaxed) : 0u;
            if (is_latched_scene_handle(hvv) && is_scene_feature(fid))
                note_scene_evaluate(hvv, fid);
        }
        if (g_handle_known.load(std::memory_order_relaxed))
            take = ((unsigned long long)(uintptr_t)h ==
                    g_sr_handle.load(std::memory_order_relaxed)) ||
                   (r307_on && is_latched_scene_handle(hvv));   // R300b
        // [RR-SHADOW 2026-12-25] A SuperSampling id=1 feature that is merely
        // latched beside an actively-evaluating Ray Reconstruction id=13 is
        // not a second owner.  Let it be observed above, but do not let its
        // publication carry a different owner_instance into the ledger (that
        // turned every LMB SR idle/recreate into EPOCH LOST and forced an End).
        if (take && r307_on && hsi >= 0)
        {
            const unsigned int fid = g_hs[hsi].id.load(std::memory_order_relaxed);
            if (fid == (unsigned int)NVSDK_NGX_Feature_SuperSampling &&
                scene_feature_has_evaluated(FEATURE_ID_RAY_RECONSTRUCTION))
            {
                take = false;
                static std::atomic<unsigned int> r134b_logs{0};
                if (r134b_logs.fetch_add(1u, std::memory_order_relaxed) < 8u)
                {
                    char shadow[360];
                    snprintf(shadow, sizeof shadow,
                             "[MGPU][R134b] SCENE OWNER PRIORITY: id=%u (SuperSampling) handle=%p is SHADOWED "
                             "by an evaluating id=%u (Ray Reconstruction) scene feature; its evaluate does not "
                             "publish and cannot change the owner. The RR owner keeps the epoch.",
                             fid, (void *)(uintptr_t)hvv, FEATURE_ID_RAY_RECONSTRUCTION);
                    mgpu::diag::info(shadow);
                }
            }
        }
        if (take && hsi >= 0) g_hs[hsi].taken.fetch_add(1, std::memory_order_relaxed);

        // Latch mode stops reading once it has a table with the fields that
        // matter. Live mode never stops, which is the whole point: a
        // resolution or DLSS preset change destroys these resources and
        // recreates them, and a handle latched across that is a dead pointer.
        if (take && m == 1 &&
            (g_tbl.have & (KEY_MVEC | KEY_MV_SCALE)) == (KEY_MVEC | KEY_MV_SCALE))
            take = false;

        if (take)
        {
            const bool published = capture(p, is_fg, (unsigned long long)(uintptr_t)h);
            if (published)
            {

            // ---- R106: THE COPY, TAKEN HERE INSTEAD OF AT A BARRIER ----
            // Before the real evaluate runs, because the game has finished
            // writing the buffer - that is why it is handing it over.
            // R118. ONLY 1 COPIES. 2 is AUTO and means "not yet": it sits
            // inert until gpu1_context measures the barrier route at zero and
            // calls set_eval_copy(1). Testing != 0 here, as this did, would
            // make auto identical to on and there would be no fallback, just
            // a second name for the same setting.
            const int ec = g_eval_copy_mode.load(std::memory_order_relaxed);
            // ---- [A-arm 2026-11-23] WHICH ROUTE IS THE LANE'S LAST WRITER ----
            //
            // Measured: 0.5.1's lane read the TRANSPORT SOURCE handle,
            // while this tree reads the CONTRACT handle ([R139b] SAME=yes) -
            // because this copy runs after the barrier route's copy every frame and overwrites it.
            // MVecContract=0 turns it off, which restores the order the two-day run delivered.
            if (ec == 1 && !mgpu::t119::mvec_contract() && cl != nullptr && g_mvec_hook_fn != nullptr)
            {
                static bool said_off = false;
                if (!said_off)
                {
                    said_off = true;
                    mgpu::diag::warn("[MGPU][R106c] MVecContract=0: the contract's evaluate copy is DISABLED, so the "
                                     "vector lane's last writer is the BARRIER route (the transport source) - the "
                                     "0.5.1 delivery order. [R139b] should now read SAME=no.");
                }
            }
            else if (ec == 1 && cl != nullptr && g_mvec_hook_fn != nullptr)
            {
                // ---- R106b: ONCE PER FRAME, AND ONLY THE SUPERSAMPLING
                //      FEATURE. THIS IS WHAT WAS CORRUPTING THE PICTURE ----
                //
                // MEASURED, Plague: eval-copies=6002 against 3001 sealed
                // frames. Exactly 2:1. This title creates TWO NGX features
                // (creates=2 - frame generation is in that folder) and both
                // were reaching the copy, so every frame got the scene's
                // vectors overwritten by frame generation's. That is strobing
                // while standing still and colour drift, exactly as reported.
                //
                // Two guards, and BOTH are required. The handle filter alone
                // is not enough because a feature can evaluate more than once
                // per frame; the frame dedupe alone is not enough because the
                // wrong feature might win the race to be first.
                //
                // If sr-handle is not known - we were not present for
                // CreateFeature - we take NOTHING here rather than guess.
                // Publishing the table from an unfiltered evaluate is a
                // reading; COPYING from one is corruption, and the two do not
                // deserve the same permissiveness.
                const unsigned long long fr =
                    g_frames.load(std::memory_order_relaxed);
                // R135. Any LATCHED scene feature, not just SuperSampling.
                // The rule is unchanged - an unidentified handle still copies
                // nothing - only the set of identified handles grew.
                const bool sr_ok =
                    g_handle_known.load(std::memory_order_relaxed) &&
                    is_latched_scene_handle((unsigned long long)(uintptr_t)h);

                if (!sr_ok || g_eval_last_frame == fr)
                {
                    g_eval_skips.fetch_add(1, std::memory_order_relaxed);
                }
                else
                {
                g_eval_last_frame = fr;
                table et;
                if (read(et) && (et.have & KEY_MVEC) != 0u && et.mvec != 0ull)
                {
                    ID3D12Resource *r = (ID3D12Resource *)(uintptr_t)et.mvec;
                    const D3D12_RESOURCE_STATES SR = (D3D12_RESOURCE_STATES)
                        (D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE |
                         D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);

                    D3D12_RESOURCE_BARRIER b = {};
                    b.Type  = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
                    b.Flags = D3D12_RESOURCE_BARRIER_FLAG_NONE;
                    b.Transition.pResource   = r;
                    b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
                    b.Transition.StateBefore = SR;
                    b.Transition.StateAfter  = D3D12_RESOURCE_STATE_COPY_SOURCE;
                    cl->ResourceBarrier(1, &b);

                    g_mvec_hook_fn((void *)cl, et.mvec);

                    b.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_SOURCE;
                    b.Transition.StateAfter  = SR;
                    cl->ResourceBarrier(1, &b);

                    g_eval_copies.fetch_add(1, std::memory_order_relaxed);
                    if (hsi >= 0)   // R300b
                    {
                        g_hs[hsi].copies.fetch_add(1, std::memory_order_relaxed);
                        g_hs[hsi].w.store(et.sub_w, std::memory_order_relaxed);
                        g_hs[hsi].hh.store(et.sub_h, std::memory_order_relaxed);
                    }
                }
                }
            }

            // R376 (0.5.1 discovery; DepthSource=1 only - absent: one relaxed load). The game's own depth, copied
            // at the same evaluate and under the same two guards as the vectors above (a latched scene handle,
            // once per frame). The copy, its checks and its state rule are depth_src.cpp.
            if (cl != nullptr && mgpu::depthsrc::wants_dlss())
            {
                const unsigned long long fr6 = g_frames.load(std::memory_order_relaxed);
                if (g_handle_known.load(std::memory_order_relaxed) &&
                    is_latched_scene_handle((unsigned long long)(uintptr_t)h) && g_r376_last_frame != fr6)
                {
                    g_r376_last_frame = fr6;
                    table dt6;
                    if (read(dt6) && (dt6.have & KEY_DEPTH) != 0u && dt6.depth != 0ull)
                        mgpu::depthsrc::on_dlss_evaluate((void *)cl, dt6.depth, dt6.render_w, dt6.render_h,
                                                         dt6.depth_x, dt6.depth_y);
                }
            }
            } // published: a refused competing owner declares/copies nothing
        }
    }

    // R121. Same late resolve as hook_create, for the same reason. Evaluate's
    // failure mode is different - it has no out-handle, so the caller is told
    // Fail and nothing is left dangling - but a DLSS evaluate that silently
    // fails for a whole window is a black frame, and the fix costs one lookup.
    pf_evaluate real_eval = t_ext_eval12 != nullptr ? t_ext_eval12 : g_real_eval;
    if (real_eval == nullptr)
    {
        HMODULE ngx = ngx_module();
        if (ngx != nullptr)
        {
            void *late = (void *)GetProcAddress(ngx, NAME_EVAL);
            if (late != nullptr && late != (void *)&hook_evaluate)
                g_real_eval = (pf_evaluate)late;
        }
        real_eval = g_real_eval;
    }
    if (real_eval == nullptr) return NVSDK_NGX_Result_Fail;
    return real_eval(cl, h, p, cb);
}

// ---- R183: COUNT THE RELEASES, AND GET OUT OF THE WAY ----
//
// The mirror of R121's rule on the create side: this hook must call through
// UNCONDITIONALLY and must never swallow a result. A feature the game believes
// it released and we did not pass on is a leak WE caused while measuring one,
// which would be the instrument becoming the fault it was built to find.
//
// The counter is incremented before the call, not after, so a release that
// crashes inside NGX still shows up as attempted. That matters: a create/release
// pair that never completes is a different shape from one that never started.
NVSDK_NGX_Result NVSDK_CONV hook_release(NVSDK_NGX_Handle *h)
{
    g_releases.fetch_add(1, std::memory_order_relaxed);

    // R180. BEFORE the real release, while the handle value is still the one
    // the evaluate filter is comparing against. Afterwards the pointer may be
    // reused by the next create and unlatching it would free the wrong slot.
    if (mgpu::t119::feature_diag())
    {   // R300f2 (T1.15, FeatureDiag=1 only): every release, with whether it was a latched scene feature.
        static std::atomic<unsigned int> rel_budget{400};
        if (rel_budget.load(std::memory_order_relaxed) > 0u)
        {
            rel_budget.fetch_sub(1u, std::memory_order_relaxed);
            const unsigned long long hv0 = (unsigned long long)(uintptr_t)h;
            char rv[300];
            snprintf(rv, sizeof rv,
                     "[MGPU][R300f2] FEATURE RELEASE handle=%p was_latched_scene=%d | creates=%llu releases=%llu (this one included)",
                     (void *)(uintptr_t)hv0, is_latched_scene_handle(hv0) ? 1 : 0,
                     (unsigned long long)g_creates.load(std::memory_order_relaxed),
                     (unsigned long long)g_releases.load(std::memory_order_relaxed));
            mgpu::diag::info(rv);
        }
    }
    unlatch_scene_handle((unsigned long long)(uintptr_t)h);

    // R300b (SceneHandleSet=1 only): g_sr_handle must not outlive its feature. If the one just released was
    // it, move it to a scene feature that is still live (0 if none), never left on a dead handle.
    if (mgpu::t119::scene_handle_set())
    {
        const unsigned long long hv = (unsigned long long)(uintptr_t)h;
        hs_release(hv);
        if (g_sr_handle.load(std::memory_order_relaxed) == hv)
        {
            unsigned long long next = 0ull;
            const unsigned int n = g_scene_handle_n.load(std::memory_order_acquire);
            for (unsigned int i = 0; i < n && i < SCENE_FEATURE_SLOTS; ++i)
            {
                const unsigned long long c = g_scene_handles[i].load(std::memory_order_relaxed);
                if (c != 0ull && c != hv) { next = c; break; }
            }
            g_sr_handle.store(next, std::memory_order_relaxed);   // the next CreateFeature fills it as before
        }
    }

    pf_release real_release = t_ext_release12 != nullptr ? t_ext_release12 : g_real_release;
    if (real_release == nullptr)
    {
        HMODULE ngx = ngx_module();
        if (ngx != nullptr)
        {
            void *late = (void *)GetProcAddress(ngx, NAME_RELEASE);
            if (late != nullptr && late != (void *)&hook_release)
                g_real_release = (pf_release)late;
        }
        real_release = g_real_release;
    }
    // No real pointer means we must not pretend to have released anything.
    // Fail is the honest answer and it is what the caller would have got had
    // the export been missing.
    if (real_release == nullptr) return NVSDK_NGX_Result_Fail;
    return real_release(h);
}

// R232. What hook_create did after the real call, moved here verbatim so the
// D3D11 create (hook_create11) shares it: fgmap learn, the R134 census line,
// the R135 scene-handle latch and the create flags. Nothing API-specific.
static void after_create(NVSDK_NGX_Feature id, NVSDK_NGX_Parameter *p,
                         NVSDK_NGX_Handle **out, NVSDK_NGX_Result r)
{
    // [ARM-PRIME 2026-12-25] Record handle -> feature_id at the only place
    // that sees every successful CreateFeature.  Scene ids share the bounded
    // R300b slots; the new line is bounded and adds no state transition.
    if (r == NVSDK_NGX_Result_Success && out != nullptr && *out != nullptr)
    {
        const unsigned long long hv = (unsigned long long)(uintptr_t)*out;
        const unsigned int idv = (unsigned int)id;
        const bool scene = is_scene_feature(idv);
        if (scene)
        {
            const int hi = hs_slot(hv);
            if (hi >= 0) g_hs[hi].id.store(idv, std::memory_order_relaxed);
        }
        static std::atomic<unsigned int> map_logs{0};
        if (map_logs.fetch_add(1u, std::memory_order_relaxed) < 64u)
        {
            char ml[320];
            snprintf(ml, sizeof ml,
                     "[MGPU][R134a] FEATURE MAP handle=%p feature_id=%u scene=%u owner_eligible=%u result=0x%08X action=record-only",
                     (void *)(uintptr_t)hv, idv, scene ? 1u : 0u, scene ? 1u : 0u, (unsigned)r);
            mgpu::diag::info(ml);
        }
    }

    // ---- R300f2 (T1.15, FeatureDiag=1 only): EVERY CREATE, WITH ITS PARAMETERS ----
    // R134 below names an id the FIRST time only. Measured (Dom, Starfield): the game creates and releases
    // DLSS features repeatedly, and after one burst it stopped calling Evaluate for minutes. One line per
    // create, up to 400 events; reading parameters changes nothing. Here in after_create, so D3D11 too.
    if (mgpu::t119::feature_diag())
    {
        static std::atomic<unsigned int> ev_budget{400};
        if (ev_budget.load(std::memory_order_relaxed) > 0u)
        {
            ev_budget.fetch_sub(1u, std::memory_order_relaxed);
            unsigned int w = 0u, hh = 0u, ow = 0u, oh = 0u, q = 0u, fl = 0u;
            const bool hw = get_u(p, K_W, w), hhh = get_u(p, K_H, hh), how = get_u(p, K_OW, ow), hoh = get_u(p, K_OH, oh);
            const bool hq = get_u(p, K_QUAL, q), hf = get_u(p, K_FLAGS, fl);
            char ev[460];
            snprintf(ev, sizeof ev,
                     "[MGPU][R300f2] FEATURE CREATE id=%u result=0x%08X handle=%p scene=%d | creates=%llu releases=%llu | "
                     "in=%d x %d out=%d x %d quality=%d createflags=0x%X",
                     (unsigned int)id, (unsigned)r, (out != nullptr) ? (void *)*out : nullptr,
                     is_scene_feature((unsigned int)id) ? 1 : 0,
                     (unsigned long long)g_creates.load(std::memory_order_relaxed),
                     (unsigned long long)g_releases.load(std::memory_order_relaxed),
                     hw ? (int)w : -1, hhh ? (int)hh : -1, how ? (int)ow : -1, hoh ? (int)oh : -1, hq ? (int)q : -1,
                     hf ? fl : 0u);
            mgpu::diag::info(ev);
        }
    }

    // D2.0 NR step one: learn which handle is frame generation. Off: one load.
    if (mgpu::fgmap::on() && r == NVSDK_NGX_Result_Success && out != nullptr && *out != nullptr)
        mgpu::fgmap::on_create((unsigned int)id, (unsigned long long)(uintptr_t)*out);

    // ---- R134: NAME EVERY FEATURE THE GAME CREATES, ONCE PER ID ----
    //
    // The latch below fires ONLY on SuperSampling, and until now nothing in
    // any log said what else a title had created. That is the difference
    // between two Cyberpunk 2077 runs on 0.2.2: one reports
    // "creates=1 sr-handle=known | eval-copies=6751 eval-skips=0" and the
    // other "eval-copies=0 eval-skips=3892". The evaluate fallback copies
    // only when the evaluating handle is the latched one, so a title whose
    // upscale is a DIFFERENT feature - Ray Reconstruction replaces the
    // separate upscale and denoise passes with one DLSS-D feature - creates
    // no SuperSampling handle at all, and every evaluate is correctly and
    // uselessly skipped.
    //
    // THIS LINE DOES NOT FIX THAT. It prints the number needed to fix it,
    // because widening the latch to an enum value nobody has measured is a
    // guess, and a wrong one silently copies frame generation's vectors over
    // the scene's - the exact corruption the filter was added to stop.
    //
    // Sixteen slots, one line each, first time only. No allocation, no lock,
    // and nothing here changes what is latched or copied.
    {
        static std::atomic<unsigned int> seen[16];
        static std::atomic<unsigned int> seen_n{0};
        bool said = false;
        const unsigned int idv = (unsigned int)id;
        const unsigned int n = seen_n.load(std::memory_order_relaxed);
        for (unsigned int i = 0; i < n && i < 16u; ++i)
            if (seen[i].load(std::memory_order_relaxed) == idv) { said = true; break; }
        if (!said && n < 16u)
        {
            seen[n].store(idv, std::memory_order_relaxed);
            seen_n.store(n + 1u, std::memory_order_relaxed);
            char fl[420];
            snprintf(fl, sizeof fl,
                     "[MGPU][R134] GAME CreateFeature: id=%u result=0x%08X handle=%p%s. "
                     "R135: the evaluate-copy filter latches the SCENE features - id=%u "
                     "(SuperSampling) and id=%u (measured as Ray Reconstruction on "
                     "Cyberpunk 2077) - and nothing else. An id absent from that set "
                     "evaluates and is skipped on purpose, which reads as eval-copies=0 "
                     "with eval-skips climbing and a lane that carries nothing while depth "
                     "keeps working. Frame generation is excluded deliberately: copying "
                     "from it overwrote the scene's vectors every frame on A Plague Tale. "
                     "IF THIS LINE NAMES AN ID OUTSIDE THE SET ON A TITLE WHOSE VECTORS "
                     "NEVER ARRIVE, that is the next number to measure - do not guess it.",
                     idv, (unsigned)r,
                     (out != nullptr) ? (void *)*out : nullptr,
                     is_scene_feature(idv)
                         ? " <- scene feature, the latch fires on this one"
                         : " <- NOT a latched scene feature, evaluates from it are skipped",
                     (unsigned int)NVSDK_NGX_Feature_SuperSampling,
                     FEATURE_ID_RAY_RECONSTRUCTION);
            mgpu::diag::info(fl);
        }
    }

    if (ok(r) && out != nullptr && *out != nullptr &&
        is_scene_feature((unsigned int)id))
    {
        // R135. g_sr_handle keeps its old meaning - the most recent scene
        // feature - because the census and the R101 report line both read it
        // and neither should change shape for this. The SET is what the
        // evaluate filter now tests against.
        g_sr_handle.store((unsigned long long)(uintptr_t)(*out),
                          std::memory_order_relaxed);
        latch_scene_handle((unsigned long long)(uintptr_t)(*out));
        g_handle_known.store(true, std::memory_order_relaxed);

        // THE ONE PLACE THE CREATE FLAGS ARE GUARANTEED TO EXIST. Read here,
        // from the block the game just used, before anything else touches it.
        unsigned int fl = 0;
        if (p != nullptr && ok(p->Get(K_FLAGS, &fl)))
        {
            g_flags.store(fl, std::memory_order_relaxed);
            g_flags_known.store(true, std::memory_order_relaxed);
        }
    }
}

NVSDK_NGX_Result NVSDK_CONV hook_create(ID3D12GraphicsCommandList *cl,
                                        NVSDK_NGX_Feature id,
                                        NVSDK_NGX_Parameter *p,
                                        NVSDK_NGX_Handle **out)
{
    g_creates.fetch_add(1, std::memory_order_relaxed);

    // ---- R121: NEVER RETURN WITHOUT ANSWERING THE OUT-HANDLE ----
    //
    // The ordering fix above closes the window that made this reachable. This
    // is the second line of defence, because the failure it produced was a
    // crash in somebody else's module and the cost of being wrong again is
    // too high to rely on one fix.
    //
    // Two changes. FIRST, try to resolve the real entry point here rather
    // than giving up - by the time anything calls us the NGX module is loaded
    // by definition, so a late resolve almost always succeeds. SECOND, if it
    // genuinely cannot be resolved, ZERO THE OUT-HANDLE before returning
    // Fail. A caller that ignores the result and dereferences *out then reads
    // a null it can be blamed for, instead of whatever was on its stack.
    pf_create real_create = t_ext_create12 != nullptr ? t_ext_create12 : g_real_create;
    if (real_create == nullptr)
    {
        HMODULE ngx = ngx_module();
        if (ngx != nullptr)
        {
            void *late = (void *)GetProcAddress(ngx, NAME_CREATE);
            if (late != nullptr && late != (void *)&hook_create)
                g_real_create = (pf_create)late;
        }
        real_create = g_real_create;
    }
    if (real_create == nullptr)
    {
        if (out != nullptr) *out = nullptr;
        mgpu::diag::error(
            "[MGPU][R121] CreateFeature reached our hook with no real entry point behind it. "
            "Returning Fail with the out-handle zeroed. THIS SHOULD NOW BE UNREACHABLE: the "
            "real pointer is published before any slot is patched. If this line appears, the "
            "ordering fix did not take and the window it closed is open again.");
        return NVSDK_NGX_Result_Fail;
    }
    const NVSDK_NGX_Result r = real_create(cl, id, p, out);
    after_create(id, p, out, r);   // R232: the post-call block, moved verbatim to after_create above
    if (id == NVSDK_NGX_Feature_FrameGeneration && r == NVSDK_NGX_Result_Success &&
        out != nullptr && *out != nullptr)
    {
        g_game_fg_handle.store((unsigned long long)(uintptr_t)*out, std::memory_order_relaxed);
        g_game_fg_declared.store(true, std::memory_order_relaxed);
    }
    return r;
}


// ---- R232: THE D3D11 THREE ----
//
// Same filters as the D3D12 hooks above (scene-feature latch, once per frame,
// nothing copied from an unidentified handle), same table capture, same
// counters. The one difference is the copy: there is no barrier on D3D11 and
// no command list of ours - the resource goes to the DX11 producer through
// g_mvec_hook11_fn, which copies it on the game's context into a shared
// texture and hops it. EvalCopy: 1 copies, 2 (auto) ALSO copies here - on
// D3D11 the evaluate is the only route there is, so auto has nothing to
// fall back from; 0 copies nothing.

NVSDK_NGX_Result NVSDK_CONV hook_evaluate11(ID3D11DeviceContext *ctx,
                                            const NVSDK_NGX_Handle *h,
                                            const NVSDK_NGX_Parameter *p,
                                            void *cb)
{
    g_evals.fetch_add(1, std::memory_order_relaxed);
    g_evals11.fetch_add(1, std::memory_order_relaxed);
    if (mgpu::fgmap::on()) fgmap_tap(h, p);

    const int m = g_mode.load(std::memory_order_relaxed);
    if (m != 0)
    {
        bool take = true;
        if (g_handle_known.load(std::memory_order_relaxed))
            take = ((unsigned long long)(uintptr_t)h ==
                    g_sr_handle.load(std::memory_order_relaxed));
        if (take && m == 1 &&
            (g_tbl.have & (KEY_MVEC | KEY_MV_SCALE)) == (KEY_MVEC | KEY_MV_SCALE))
            take = false;
        if (take)
        {
            const bool published = capture(p, false, (unsigned long long)(uintptr_t)h);
            const int ec = published ? g_eval_copy_mode.load(std::memory_order_relaxed) : 0;
            if (ec != 0 && ctx != nullptr && g_mvec_hook11_fn != nullptr)
            {
                const unsigned long long fr = g_frames.load(std::memory_order_relaxed);
                const bool sr_ok =
                    g_handle_known.load(std::memory_order_relaxed) &&
                    is_latched_scene_handle((unsigned long long)(uintptr_t)h);
                if (!sr_ok || g_eval_last_frame == fr)
                {
                    g_eval_skips.fetch_add(1, std::memory_order_relaxed);
                    g_skips11.fetch_add(1, std::memory_order_relaxed);
                }
                else
                {
                    g_eval_last_frame = fr;
                    table et;
                    if (read(et) && (et.have & KEY_MVEC) != 0u && et.mvec != 0ull)
                    {
                        g_mvec_hook11_fn((void *)ctx, et.mvec);
                        g_eval_copies.fetch_add(1, std::memory_order_relaxed);
                        g_copies11.fetch_add(1, std::memory_order_relaxed);
                    }
                }
            }
        }
    }

    pf_evaluate11 real_eval11 = t_ext_eval11 != nullptr ? t_ext_eval11 : g_real_eval11;
    if (real_eval11 == nullptr)
    {
        HMODULE ngx = ngx_module();
        if (ngx != nullptr)
        {
            void *late = (void *)GetProcAddress(ngx, NAME_EVAL11);
            if (late != nullptr && late != (void *)&hook_evaluate11)
                g_real_eval11 = (pf_evaluate11)late;
        }
        real_eval11 = g_real_eval11;
    }
    if (real_eval11 == nullptr) return NVSDK_NGX_Result_Fail;
    return real_eval11(ctx, h, p, cb);
}

NVSDK_NGX_Result NVSDK_CONV hook_release11(NVSDK_NGX_Handle *h)
{
    g_releases.fetch_add(1, std::memory_order_relaxed);
    unlatch_scene_handle((unsigned long long)(uintptr_t)h);
    pf_release real_release11 = t_ext_release11 != nullptr ? t_ext_release11 : g_real_release11;
    if (real_release11 == nullptr)
    {
        HMODULE ngx = ngx_module();
        if (ngx != nullptr)
        {
            void *late = (void *)GetProcAddress(ngx, NAME_RELEASE11);
            if (late != nullptr && late != (void *)&hook_release11)
                g_real_release11 = (pf_release)late;
        }
        real_release11 = g_real_release11;
    }
    if (real_release11 == nullptr) return NVSDK_NGX_Result_Fail;
    return real_release11(h);
}

NVSDK_NGX_Result NVSDK_CONV hook_create11(ID3D11DeviceContext *ctx,
                                          NVSDK_NGX_Feature id,
                                          NVSDK_NGX_Parameter *p,
                                          NVSDK_NGX_Handle **out)
{
    g_creates.fetch_add(1, std::memory_order_relaxed);
    pf_create11 real_create11 = t_ext_create11 != nullptr ? t_ext_create11 : g_real_create11;
    if (real_create11 == nullptr)
    {
        HMODULE ngx = ngx_module();
        if (ngx != nullptr)
        {
            void *late = (void *)GetProcAddress(ngx, NAME_CREATE11);
            if (late != nullptr && late != (void *)&hook_create11)
                g_real_create11 = (pf_create11)late;
        }
        real_create11 = g_real_create11;
    }
    if (real_create11 == nullptr)
    {
        if (out != nullptr) *out = nullptr;
        mgpu::diag::error("[MGPU][R121] D3D11 CreateFeature reached our hook with no real entry point "
                          "behind it. Returning Fail with the out-handle zeroed (R232).");
        return NVSDK_NGX_Result_Fail;
    }
    const NVSDK_NGX_Result r = real_create11(ctx, id, p, out);
    {
        static std::atomic<bool> said{false};
        if (!said.exchange(true))
            mgpu::diag::info("[MGPU][R232] the game creates its DLSS feature on D3D11 "
                             "(NVSDK_NGX_D3D11_CreateFeature seen): the D3D11 evaluate tap is live.");
    }
    after_create(id, p, out, r);
    return r;
}


// Kept capture callbacks use this only as a last-resort original lookup.
// It never walks another module and never writes memory.
HMODULE ngx_module()
{
    HMODULE m = GetModuleHandleW(L"_nvngx.dll");
    if (m == nullptr) m = GetModuleHandleW(L"nvngx.dll");
    return m;
}

std::mutex g_install_cs;   // serialises arm_external only (no install path exists)

} // namespace

// [CAM 2026-11-29] read_camera is PUBLIC, so it lives OUTSIDE the anonymous namespace (the state it
// reads stays inside it). Declared in calibrator.hpp; the definition sits here for that reason alone.
bool read_camera(cam &out)
{
    // Bounded, never blocking - the same four-try seqlock read `read(table&)` uses.
    for (int i = 0; i < 4; ++i)
    {
        const unsigned s1 = g_cam_seq.load(std::memory_order_acquire);
        if ((s1 & 1u) != 0u || s1 == 0u) continue;
        std::atomic_thread_fence(std::memory_order_acquire);
        out = g_cam_pub;
        std::atomic_thread_fence(std::memory_order_acquire);
        if (g_cam_seq.load(std::memory_order_acquire) == s1) return true;
    }
    return false;
}

// [M2 2026-12-05] The pass/SceneInfo camera. A separate publish slot and the same bounded read, so
// a source that publishes on the game's render thread cannot tear the DLSS-G block's reader.
bool read_camera_external(cam &out)
{
    for (int i = 0; i < 4; ++i)
    {
        const unsigned s1 = g_camx_seq.load(std::memory_order_acquire);
        if ((s1 & 1u) != 0u || s1 == 0u) continue;
        std::atomic_thread_fence(std::memory_order_acquire);
        out = g_camx_pub;
        std::atomic_thread_fence(std::memory_order_acquire);
        if (g_camx_seq.load(std::memory_order_acquire) == s1) return true;
    }
    return false;
}

bool publish_camera_external(const cam &c)
{
    // [SYNTHESIS 2026-12-06] A LENS-ONLY CAMERA IS A CAMERA. The guard used to require a matrix because the
    // only writer was the SceneInfo provider. A title that states cameraNear/Far/Fov in its upscaler call (the
    // legacy FSR2 dispatch does, and OptiScaler feeds exactly those three to NGX) has no matrix to give - and
    // the consumer already knows what to do with four scalars: gpu1_context.cpp builds the projection from
    // them with the reference's XMMatrixPerspectiveFovLH (plus the inverted-depth near/far swap), and only the
    // VIEW needs a basis. Refusing the lens would have been a guard against a case that was never reached, at
    // the cost of the only camera this title can state.
    if (c.src == 0u || (!c.v2c_ok && !c.w2v_ok && !c.lens_ok)) return false;
    // The writer is at most one game thread per frame; the lock cannot be held by a reader (readers
    // are lock-free) and the critical section is a 200-byte copy.
    std::lock_guard<std::mutex> lock(g_camx_write);
    g_camx_seq.fetch_add(1u, std::memory_order_release);
    std::atomic_thread_fence(std::memory_order_release);
    g_camx_pub = c;
    std::atomic_thread_fence(std::memory_order_release);
    g_camx_seq.fetch_add(1u, std::memory_order_release);
    return true;
}

// ---------------------------------------------------------------------------

std::atomic<int> g_jmode{0};
float g_jpx = 0.0f, g_jpy = 0.0f;
bool  g_jprobed = false;

void set_mvec_hook(void (*fn)(void *, unsigned long long))
{
    g_mvec_hook_fn = fn;
}

// R232.
void set_mvec_hook_d3d11(void (*fn)(void *, unsigned long long))
{
    g_mvec_hook11_fn = fn;
}

bool game_fg_declared()
{
    return g_game_fg_declared.load(std::memory_order_relaxed);
}

bool game_fg_active()
{
    if (!g_game_fg_declared.load(std::memory_order_relaxed)) return false;
    const unsigned long long t = g_game_fg_last_ms.load(std::memory_order_relaxed);
    return t != 0ull && (GetTickCount64() - t) <= 100ull;   // the game evaluates it every rendered frame
}

int eval_copy_mode()
{
    return g_eval_copy_mode.load(std::memory_order_relaxed);
}

unsigned long long eval_copies()
{
    return g_eval_copies.load(std::memory_order_relaxed);
}

unsigned long long scene_captures()   // R281
{
    return g_captures.load(std::memory_order_relaxed);
}

unsigned long long table_writes()
{
    return g_table_writes.load(std::memory_order_acquire);
}

unsigned long long fg_captures()      // [N1-b] the subset of scene_captures() that came from the frame generator
{
    return g_fg_captures.load(std::memory_order_relaxed);
}

bool installed()   // R281
{
    return g_installed.load(std::memory_order_relaxed);
}

bool game_ngx()   // R283
{
    return g_resolved.load(std::memory_order_relaxed) != 0ull;
}

void eval_threads(unsigned long *first, unsigned long *last, unsigned *changes)   // R283
{
    *last    = g_eval_tid_last.load(std::memory_order_acquire);
    *first   = g_eval_tid_first.load(std::memory_order_relaxed);
    *changes = g_eval_tid_changes.load(std::memory_order_relaxed);
}

void set_eval_copy(int mode)
{
    g_eval_copy_mode.store(mode, std::memory_order_relaxed);
}

bool g_scale_said = false;

void override_scale_values(float &sx, float &sy, float game_sx, float game_sy, unsigned mv_low_res)
{
    if (game_sx == 0.0f || game_sy == 0.0f) return;

    if (!g_scale_said)
    {
        g_scale_said = true;
        char sl[420];
        std::snprintf(sl, sizeof sl,
            "[MGPU][R105] MVecScale NOW READ, NOT TYPED: ini said %.4f,%.4f - the game "
            "says %.4f,%.4f (MVLowRes=%u). If those differ, the ini was wrong and this "
            "is the fix; the ini value is still what gets used on any title where the "
            "calibrator does not resolve.",
            (double)sx, (double)sy, (double)game_sx, (double)game_sy,
            mv_low_res);
        mgpu::diag::info(sl);
    }

    sx = game_sx;
    sy = game_sy;
}

void override_scale(float &sx, float &sy)
{
    table t;
    if (!read(t)) return;
    if ((t.have & KEY_MV_SCALE) == 0u) return;
    override_scale_values(sx, sy, t.mv_scale_x, t.mv_scale_y, t.mv_low_res);
}

// T1.19 (Dom, T1.11 audit; JitterFallback=sync|zero only): bring R104's previous-jitter state up to date
// when the slot path applied the offset for this evaluate instead.
void sync_jitter_state_values(bool have_jitter, bool mv_jittered, float jitter_x, float jitter_y)
{
    if (!have_jitter || mv_jittered) return;   // same gates as apply_jitter_offset
    g_jpx = jitter_x;
    g_jpy = jitter_y;
}

void sync_jitter_state()
{
    table t;
    if (!read(t)) return;
    sync_jitter_state_values((t.have & KEY_JITTER) != 0u, t.mv_jittered != 0u,
                             t.jitter_x, t.jitter_y);
}

unsigned long long feature_creates()   { return g_creates.load(std::memory_order_relaxed); }
unsigned long long feature_releases()  { return g_releases.load(std::memory_order_relaxed); }
unsigned long long feature_evaluates() { return g_evals.load(std::memory_order_relaxed); }   // T1.16: ALL handles

unsigned int feature_id_of_handle(unsigned long long handle)
{
    if (handle == 0ull) return 0u;
    for (int i = 0; i < 4; ++i)
        if (g_hs[i].h.load(std::memory_order_relaxed) == handle)
            return g_hs[i].id.load(std::memory_order_relaxed);
    return 0u;
}

scene_eval_activity latest_scene_evaluate()
{
    scene_eval_activity out{};
    for (int attempt = 0; attempt < 4; ++attempt)
    {
        const unsigned long long s1 = g_scene_eval_seq.load(std::memory_order_acquire);
        out.seq = s1;
        out.handle = g_scene_eval_handle.load(std::memory_order_relaxed);
        out.eval_frame = g_scene_eval_frame.load(std::memory_order_relaxed);
        out.feature_id = g_scene_eval_id.load(std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_acquire);
        if (g_scene_eval_seq.load(std::memory_order_relaxed) == s1) return out;
    }
    return out;
}

void set_jitter_mode(int mode)
{
    g_jmode.store(mode, std::memory_order_relaxed);
}

// ---- R180 ----
void set_sf_path(int mode)
{
    g_sf_path.store(mode, std::memory_order_relaxed);
}

unsigned long long latch_refused()
{
    return g_latch_refused.load(std::memory_order_relaxed);
}

bool sf_path_should_promote()
{
    // Only from ABSENT. An explicit 0 is the operator's answer and is not
    // second-guessed by a heuristic; an explicit 1 has nothing to promote.
    if (g_sf_path.load(std::memory_order_relaxed) != -2) return false;
    if (g_latch_refused.load(std::memory_order_relaxed) == 0ull) return false;
    bool expected = false;
    // Once per process, whoever asks first.
    return g_sf_promoted.compare_exchange_strong(expected, true,
                                                 std::memory_order_relaxed);
}

void apply_jitter_offset_values(void *nr_params, float sx, float sy,
                                bool have_jitter, bool mv_jittered,
                                float jitter_x, float jitter_y)
{
    const int m = g_jmode.load(std::memory_order_relaxed);
    if (m == 0 || nr_params == nullptr) return;
    if (!have_jitter) return;
    if (mv_jittered) return;      // the game already baked it in

    // THE DELTA, not the absolute. A motion vector describes frame N-1 -> N
    // and the two frames were jittered differently, so the correction is the
    // difference between them. That part is settled by reasoning; only the
    // SIGN is left for the rig, which is what InvertJitter is for.
    const float g  = (m < 0) ? -1.0f : 1.0f;
    const float ax = (sx != 0.0f) ? sx : 1.0f;
    const float ay = (sy != 0.0f) ? sy : 1.0f;
    const float ox = g * (jitter_x - g_jpx) / ax;
    const float oy = g * (jitter_y - g_jpy) / ay;
    g_jpx = jitter_x;
    g_jpy = jitter_y;

    NVSDK_NGX_Parameter *p = (NVSDK_NGX_Parameter *)nr_params;

    // Two spellings: DLSS-NR's private set is undocumented, MV.Offset.X/Y is
    // NGX's generic name. Setting a key the snippet does not know is inert.
    p->Set("DLSSNR.MVecOffsetX", ox);
    p->Set("DLSSNR.MVecOffsetY", oy);
    p->Set("MV.Offset.X", ox);
    p->Set("MV.Offset.Y", oy);

    if (!g_jprobed)
    {
        g_jprobed = true;
        float a = 0.0f, b = 0.0f;
        const bool k1 = ok(p->Get("DLSSNR.MVecOffsetX", &a));
        const bool k2 = ok(p->Get("MV.Offset.X", &b));
        char jl[520];
        std::snprintf(jl, sizeof jl,
            "[MGPU][R104] JITTER COMP mode=%d | DLSSNR.MVecOffsetX readback=%d (%.6f) | "
            "MV.Offset.X readback=%d (%.6f) | first delta %.6f,%.6f in VECTOR units "
            "(MVecScale %.1f,%.1f, raw jitter %.4f,%.4f). BOTH readbacks 0 means DLSS-NR "
            "has no motion vector offset parameter and this needs a compute pass on the "
            "MVec copy - that is the finding, not a failure. Either one non-zero means the "
            "fix is LIVE and only the sign is open: if the skin looks worse, set "
            "InvertJitter=1 and run again. No rebuild for that.",
            m, (int)k1, (double)a, (int)k2, (double)b, (double)ox, (double)oy,
            (double)ax, (double)ay, (double)jitter_x, (double)jitter_y);
        mgpu::diag::info(jl);
    }
}

void apply_jitter_offset(void *nr_params, float sx, float sy)
{
    table t;
    if (!read(t)) return;
    apply_jitter_offset_values(nr_params, sx, sy,
                               (t.have & KEY_JITTER) != 0u, t.mv_jittered != 0u,
                               t.jitter_x, t.jitter_y);
}

bool read(table &out)
{
    if (g_captures.load(std::memory_order_relaxed) == 0) return false;

    // Bounded, never blocking. Four tries is far more than a writer that only
    // copies a POD struct will ever need, and giving up costs one frame of
    // staleness rather than a wait on the frame path.
    for (int i = 0; i < 4; ++i)
    {
        const unsigned s1 = g_seq.load(std::memory_order_acquire);
        if ((s1 & 1u) != 0u) continue;
        std::atomic_thread_fence(std::memory_order_acquire);
        out = g_tbl;
        std::atomic_thread_fence(std::memory_order_acquire);
        if (g_seq.load(std::memory_order_acquire) == s1) return true;
    }
    return false;
}

void note_frame()
{
    const unsigned long long f =
        g_frames.fetch_add(1, std::memory_order_relaxed) + 1;
    if (!g_installed.load(std::memory_order_relaxed)) return;

    // The periodic report, on the SAME 300-frame cadence as the MVEC
    // copies/missing line, so the two can be read side by side without
    // interpolating between different clocks - which is exactly what reading
    // the Plague Tale run cost.
    if ((f % 300ull) == 0ull) log_summary();
}

void log_summary()
{
    table t{};
    const bool have = read(t);

    const unsigned long long f  = g_frames.load(std::memory_order_relaxed);
    const unsigned long long ns = g_cost_ns.load(std::memory_order_relaxed);
    const double per_frame = (f != 0) ? (double)ns / (double)f : 0.0;

    // [CALIB-PURGE 2026-12-27] There is no installer/rung/site/rescan to
    // report: this summary describes the always-live table captured from the
    // NGX inline hook. Old mode/rung/slots/modules/gpa fields are gone.
    char line[5600];
    int w = std::snprintf(line, sizeof line,
        "[MGPU][R101] CALIBRATOR mode=live source=inline-NGX "
        "| creates=%llu releases=%llu live=%lld sr-handle=%s "
        "| latch: freed=%llu reused=%llu REFUSED=%llu "
        "| evaluates=%llu captured=%llu "
        "| cost %.0f ns/frame | eval-copies=%llu eval-skips=%llu. "
        "R183: LIVE IS CREATES MINUS RELEASES and it is the field to read. A live "
        "count that climbs without bound means the title is not releasing what it "
        "recreates - a leak on the GAME's adapter, which is the same adapter our "
        "ring heap sits on. A live count that stays at one or two while creates "
        "climbs means recreation is matched and the pressure is somewhere else. A "
        "NEGATIVE live means we are missing creates rather than that releases "
        "exceeded them: some route resolved ReleaseFeature past our hooks, and the "
        "number is then a floor, not a count. R180: REFUSED is the one that must stay at zero. It counts scene features the latch set had no room for, and every one of them is a feature whose evaluates are skipped for the rest of the run. Four slots, freed on release since 0.2.5-dev; before that the set was append-only and a fifth create killed the velocity lane permanently. ",
        g_creates.load(std::memory_order_relaxed),
        g_releases.load(std::memory_order_relaxed),
        (long long)g_creates.load(std::memory_order_relaxed) -
            (long long)g_releases.load(std::memory_order_relaxed),
        g_handle_known.load(std::memory_order_relaxed) ? "known" : "UNFILTERED",
        g_unlatches.load(std::memory_order_relaxed),
        g_relatches.load(std::memory_order_relaxed),
        g_latch_refused.load(std::memory_order_relaxed),
        g_evals.load(std::memory_order_relaxed),
        g_captures.load(std::memory_order_relaxed),
        per_frame, g_eval_copies.load(std::memory_order_relaxed),
        g_eval_skips.load(std::memory_order_relaxed));

    if (have && w > 0 && w < (int)sizeof line)
    {
        w += std::snprintf(line + w, sizeof line - (size_t)w,
            "|| THE GAME'S OWN TABLE: color=0x%llx depth=0x%llx MVEC=0x%llx "
            "output=0x%llx | MVecScale %.4f,%.4f | jitter %.4f,%.4f | Reset=%u "
            "| CreateFlags=0x%x -> DepthInverted=%u MVLowRes=%u MVJittered=%u "
            "IsHDR=%u AutoExposure=%u | quality=%u | NGX Width/Height %ux%u, "
            "OutWidth/OutHeight %ux%u | dynamic %ux%u..%ux%u | subrect %ux%u at color(%u,%u) "
            "depth(%u,%u) MV(%u,%u) out(%u,%u) | have=0x%x. ",
            t.color, t.depth, t.mvec, t.output,
            (double)t.mv_scale_x, (double)t.mv_scale_y,
            (double)t.jitter_x, (double)t.jitter_y, t.reset,
            t.create_flags, t.depth_inverted, t.mv_low_res, t.mv_jittered,
            t.is_hdr, t.auto_exposure, t.perf_quality,
            t.render_w, t.render_h, t.display_w, t.display_h,
            t.dyn_min_w, t.dyn_min_h, t.dyn_max_w, t.dyn_max_h,
            t.sub_w, t.sub_h, t.color_x, t.color_y, t.depth_x, t.depth_y,
            t.mvec_x, t.mvec_y, t.out_x, t.out_y, t.have);
    }

    if (w > 0 && w < (int)sizeof line)
    {
        std::snprintf(line + w, sizeof line - (size_t)w,
            "|| HOW TO READ IT: creates=0 means this title did not create an NGX feature in the observed "
            "calls (for example upscaling is off); evaluates counts every captured evaluate, including "
            "the frame generator, and captured is the subset read into the table. sr-handle=UNFILTERED "
            "means CreateFeature was not seen for the scene handle. MVecScale/MVEC here are the game's "
            "own declared numbers. Width/Height and OutWidth/OutHeight are printed by their NGX key "
            "names, not relabelled render/display.");
    }
    mgpu::diag::info(line);

    if (mgpu::t119::scene_handle_set())
    {   // R300b: who evaluates, who is taken, who is copied. The line that says whether coverage is fixed.
        char hl[1400]; int hw = std::snprintf(hl, sizeof hl,
            "[MGPU][R300b] SCENE HANDLES SceneHandleSet=1 (evals = every NGX evaluate seen; taken = passed the filter; "
            "copies = a vector was recorded):");
        for (int i = 0; i < 4 && hw > 0 && (size_t)hw < sizeof hl; ++i)
        {
            const unsigned long long hv = g_hs[i].h.load(std::memory_order_relaxed);
            if (hv == 0ull) continue;
            hw += std::snprintf(hl + hw, sizeof hl - (size_t)hw,
                " | h=%p feature_id=%u evals=%llu taken=%llu copies=%llu extent=%ux%u latched=%d sr=%d sr_last_created=%d",
                (void *)(uintptr_t)hv,
                g_hs[i].id.load(std::memory_order_relaxed),
                (unsigned long long)g_hs[i].evals.load(std::memory_order_relaxed),
                (unsigned long long)g_hs[i].taken.load(std::memory_order_relaxed),
                (unsigned long long)g_hs[i].copies.load(std::memory_order_relaxed),
                g_hs[i].w.load(std::memory_order_relaxed), g_hs[i].hh.load(std::memory_order_relaxed),
                is_latched_scene_handle(hv) ? 1 : 0,
                g_sr_handle.load(std::memory_order_relaxed) == hv ? 1 : 0,
                g_sr_handle.load(std::memory_order_relaxed) == hv ? 1 : 0);
        }
        if (hw > 0 && (size_t)hw < sizeof hl)
            hw += std::snprintf(hl + hw, sizeof hl - (size_t)hw,
                " || retired handles=%llu evals=%llu taken=%llu copies=%llu",
                (unsigned long long)g_hs_ret_n.load(std::memory_order_relaxed),
                (unsigned long long)g_hs_ret_evals.load(std::memory_order_relaxed),
                (unsigned long long)g_hs_ret_taken.load(std::memory_order_relaxed),
                (unsigned long long)g_hs_ret_copies.load(std::memory_order_relaxed));
        mgpu::diag::info(hl);
    }
}

// ---- NGX inline-hook table capture (alt_ngx_hook.cpp). This is the ONLY route. ----
// [CALIB-PURGE 2026-12-27] No installer, rung, data scan or GPa interception
// exists any more. arm_external arms the live table reader (mode 2 = every
// evaluate) without writing any import slot, data word or code byte of the game.
bool arm_external(void *real_create12, void *real_evaluate12, void *real_release12,
                  void *real_create11, void *real_evaluate11, void *real_release11)
{
    if (real_evaluate12 == nullptr && real_evaluate11 == nullptr) return false;
    std::lock_guard<std::mutex> lk(g_install_cs);
    const bool first = !g_installed.load(std::memory_order_relaxed);
    if (first)
    {
        qpc_init();
        g_mode.store(2, std::memory_order_relaxed);   // live table capture: every evaluate
        g_resolved.store(1ull, std::memory_order_relaxed);
        g_installed.store(true, std::memory_order_relaxed);
    }
    // A later NGX module adds its own trampoline set. Globals remain a
    // fallback for non-alt paths; altngx detours supply the precise originals
    // through the thread-local record on every call.
    if (real_create12 != nullptr) g_real_create = (pf_create)real_create12;
    if (real_evaluate12 != nullptr) g_real_eval = (pf_evaluate)real_evaluate12;
    if (real_release12 != nullptr) g_real_release = (pf_release)real_release12;
    if (real_create11 != nullptr) g_real_create11 = (pf_create11)real_create11;
    if (real_evaluate11 != nullptr) g_real_eval11 = (pf_evaluate11)real_evaluate11;
    if (real_release11 != nullptr) g_real_release11 = (pf_release)real_release11;
    if (first)
    {
        char line[520];
        std::snprintf(line, sizeof line,
            "[MGPU][R377] NGX TABLE CAPTURE ARMED BY INLINE HOOK (always-live, source=inline-NGX). "
            "No installer exists: no import slot, data word or code byte of any module is written by the table reader. "
            "D3D12=%s D3D11=%s; table/latch/copies run only from the NGX detours.",
            real_evaluate12 ? "YES" : "no", real_evaluate11 ? "YES" : "no");
        mgpu::diag::info(line);
    }
    return true;
}
void external_use_originals(const external_originals &o)
{
    t_ext_create12 = (pf_create)o.create12;
    t_ext_eval12 = (pf_evaluate)o.evaluate12;
    t_ext_release12 = (pf_release)o.release12;
    t_ext_create11 = (pf_create11)o.create11;
    t_ext_eval11 = (pf_evaluate11)o.evaluate11;
    t_ext_release11 = (pf_release)o.release11;
}
void external_clear_originals()
{
    t_ext_create12 = nullptr; t_ext_eval12 = nullptr; t_ext_release12 = nullptr;
    t_ext_create11 = nullptr; t_ext_eval11 = nullptr; t_ext_release11 = nullptr;
}
int external_create(void *cmd_list, int feature, void *params, void **out_handle)
{
    return (int)hook_create((ID3D12GraphicsCommandList *)cmd_list, (NVSDK_NGX_Feature)feature,
                            (NVSDK_NGX_Parameter *)params, (NVSDK_NGX_Handle **)out_handle);
}
int external_evaluate(void *cmd_list, const void *handle, const void *params, void *cb)
{
    return (int)hook_evaluate((ID3D12GraphicsCommandList *)cmd_list, (const NVSDK_NGX_Handle *)handle,
                              (const NVSDK_NGX_Parameter *)params, cb);
}
int external_release(void *handle)
{
    return (int)hook_release((NVSDK_NGX_Handle *)handle);
}
int external_create11(void *device_context, int feature, void *params, void **out_handle)
{
    return (int)hook_create11((ID3D11DeviceContext *)device_context, (NVSDK_NGX_Feature)feature,
                              (NVSDK_NGX_Parameter *)params, (NVSDK_NGX_Handle **)out_handle);
}
int external_evaluate11(void *device_context, const void *handle, const void *params, void *cb)
{
    return (int)hook_evaluate11((ID3D11DeviceContext *)device_context, (const NVSDK_NGX_Handle *)handle,
                                (const NVSDK_NGX_Parameter *)params, cb);
}
int external_release11(void *handle)
{
    return (int)hook_release11((NVSDK_NGX_Handle *)handle);
}
bool external_scene_known(unsigned long long handle)
{
    if (handle == 0ull) return false;
    if (g_handle_known.load(std::memory_order_relaxed) &&
        g_sr_handle.load(std::memory_order_relaxed) == handle) return true;
    return is_latched_scene_handle(handle);
}
void external_note_scene(unsigned long long handle)
{
    if (handle == 0ull) return;
    latch_scene_handle(handle);
    g_sr_handle.store(handle, std::memory_order_relaxed);
    g_handle_known.store(true, std::memory_order_relaxed);
}

// ---- R381 (0.5.1 discovery): the door of the FSR contract route (alt_ffx_hook.cpp, FfxHook=1 only) ----
// R382a: one count per FSR contract publish, apart from the DLSS evaluate count (N01950's design, PR dllmain
// "THE GATE IS PROVIDER-BLIND"). HistoryGate reads it to know the game handed this frame to an upscaler. The DLSS
// count is NOT moved: it also starts the MVecBarrierSource=2 tail copy, and an FSR frame starting that copy
// would be a second writer of the vector lane.
static std::atomic<unsigned long long> g_contract_frames{0};
unsigned long long contract_frame_counter() { return g_contract_frames.load(std::memory_order_relaxed); }

bool publish_external(table t, unsigned char src, unsigned long long *commit_out)
{
    // [CALIB-PURGE] No mode/installer gate: FFX/FSR2/RE/Feeder publish into the
    // same always-live table; read() asks only whether anything was captured.
    t.frame = g_frames.load(std::memory_order_relaxed);
    t.evals = g_evals.load(std::memory_order_relaxed);
    // [DF-19 2026-11-25] SAME TABLE, SAME MERGE RULE, AND NOW LABELLED. The FFX upscale call is the
    // provider that actually drove this frame's guides; labelling it lets [R139b] and any future
    // consumer tell it apart from a DLSS evaluate's table.
    t.src = src;   // 2 = FFX upscale dispatch, 3 = the RE4 pass-hash route (F3), 4 = the legacy FSR2 API / AOB route (M3)
    // [PUB 2026-12-11] A CALLER THAT DOES NOT SAY HOW STRONG ITS EVIDENCE IS IS A DECLARATION: every
    // route that predates this field hands over something the game itself stated, and filling 1 here
    // is what keeps every one of them byte-for-byte the behaviour it had before the field existed.
    // The DX11 tap route sets 3 explicitly and game_contract_seen() ignores anything below 1.
    if (t.evidence == 0u) t.evidence = 1u;
    {
        std::lock_guard<std::mutex> lock(g_pub_cs);
        if (!commit_table_locked(t, src, t.evidence)) return false;
    }
    g_contract_frames.fetch_add(1ull, std::memory_order_relaxed);
    g_captures.fetch_add(1, std::memory_order_relaxed);
    if (commit_out != nullptr) *commit_out = t.commit;
    return true;
}

bool contract_owner_read(mgpu::contract::owner_epoch &out)
{
    std::lock_guard<std::mutex> lock(g_pub_cs);
    out = g_owner_epoch;
    return true;
}

bool begin_contract_epoch(mgpu::contract::owner_epoch &out)
{
    std::lock_guard<std::mutex> lock(g_pub_cs);
    mgpu::contract::begin_epoch(g_owner_epoch);
    invalidate_table_locked(static_cast<unsigned>(g_owner_epoch.epoch));
    out = g_owner_epoch;
    char l[360];
    snprintf(l, sizeof l,
             "[MGPU][OWNER] EPOCH %llu state=%s owner=%u instance=0x%llx geometry=%ux%u/%ux%u. "
             "The epoch boundary is explicit (stream arm); no mid-epoch owner fallback is allowed.",
             g_owner_epoch.epoch, mgpu::contract::owner_state_name(g_owner_epoch.state),
             (unsigned)g_owner_epoch.src, (unsigned long long)g_owner_epoch.instance,
             g_owner_epoch.render_w, g_owner_epoch.render_h,
             g_owner_epoch.display_w, g_owner_epoch.display_h);
    mgpu::diag::info(l);
    return true;
}

// [REARM 2026-12-24] Explicit operator re-arm after the upstream upscaler was
// toggled/rebuilt.  A still-bound old owner must NOT be carried into this new
// epoch: that would let the old instance re-bind before the replacement exists.
// Force pending + clear the owner/table ticket; only a later accepted
// publication can bind the new epoch.  No stream/GPU resource is touched here.
bool reset_contract_epoch(mgpu::contract::owner_epoch &out, bool new_provider_scope)
{
    std::lock_guard<std::mutex> lock(g_pub_cs);
    mgpu::contract::reset_epoch(g_owner_epoch, new_provider_scope);
    g_owner_reset_serial.store(g_owner_epoch.reset_serial, std::memory_order_release);
    invalidate_table_locked(static_cast<unsigned>(g_owner_epoch.epoch));
    out = g_owner_epoch;
    char l[420];
    snprintf(l, sizeof l,
             "[MGPU][OWNER] REARM EPOCH %llu forced state=pending src=none instance=0: old owner/table invalidated; "
             "waiting for a NEW accepted declaration before any guide is committed.",
             g_owner_epoch.epoch);
    mgpu::diag::info(l);
    return true;
}

unsigned long long contract_reset_serial()
{
    return g_owner_reset_serial.load(std::memory_order_acquire);
}

void lock_no_contract_epoch(unsigned long long expected_epoch)
{
    std::lock_guard<std::mutex> lock(g_pub_cs);
    if (g_owner_epoch.epoch != expected_epoch || g_owner_epoch.state != mgpu::contract::owner_state::pending)
        return;
    mgpu::contract::lock_no_contract(g_owner_epoch, expected_epoch);
    char l[300];
    snprintf(l, sizeof l,
             "[MGPU][OWNER] EPOCH %llu LOCKED no-contract before its first sealed frame; "
             "non-contract/Feeder routes may feed this epoch, a late contract publication must wait "
             "for an explicit restart.", g_owner_epoch.epoch);
    mgpu::diag::info(l);
}

void set_contract_fault(unsigned mask)
{
    g_contract_fault.store(mask, std::memory_order_relaxed);
}

} // namespace calibrator
} // namespace mgpu
