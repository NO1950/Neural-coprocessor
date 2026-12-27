// MGPU Bridge - contract owner / epoch / guide-pair record.
//
// This is the CPU-only state shared by the calibrator publisher and the GPU
// producer's seal.  It is deliberately small: one active contract owner per
// stream epoch, one latch for the contract geometry, and a bounded set of
// handles declared by that same owner at that same geometry.  It is not a
// provider registry and does not select fields inside a consumer.
//
// Invariants:
//   * a guide owner (NGX, FFX, the FSR2 pass chain, legacy FSR2) binds once
//     per epoch; another owner, another feature/context instance, or another
//     geometry marks the epoch lost instead of switching source;
//   * a lost epoch needs an explicit begin_epoch() (a new stream arm) before
//     any owner can bind again;
//   * an epoch that starts without a bound contract is locked to the
//     no-contract route; a late contract cannot take it over by stealth;
//   * legal handle changes are those observed inside the same owner, epoch,
//     instance and geometry.  They are collected in a bounded handle set.

#pragma once

#include <cstdint>

namespace mgpu
{
namespace contract
{

using u8  = std::uint8_t;
using u64 = std::uint64_t;

// Publication labels already used by calibrator::table.
enum : u8
{
    SRC_NONE       = 0,
    SRC_NGX        = 1,
    SRC_FFX        = 2,
    SRC_FSR2_CHAIN = 3,
    SRC_FSR2_API   = 4,
    SRC_RE_SCENE   = 5,
    SRC_DX11_TAP   = 6,
    SRC_FEEDER     = 8,   // [FEEDER 2026-12-24] synthetic guide provider (Feeder shader + generic depth); 7 is reserved by luma_provider.cpp's next-step note
};

inline bool is_guide_owner_family(u8 src)
{
    // [OWNER 2026-12-23] RE Scene (src=5) is a real owner when it is the
    // active feed: dllmain's R139c copies its declared depth/MV on ReShade's
    // submitted finish-effects list.  It is suppressed by re_provider while
    // an FSR2/NGX chain is the owner, so including it here does not create a
    // second writer.  src=6 remains description-only and never binds.
    return (src >= SRC_NGX && src <= SRC_RE_SCENE) || src == SRC_FEEDER;
}

enum class owner_state : u8
{
    pending     = 0,   // before the first sealed frame / explicit restart
    bound       = 1,   // one owner owns depth+MV for this epoch
    lost        = 2,   // owner/instance/geometry changed; restart required
    no_contract = 3,   // epoch locked to the no-contract route
};

struct owner_epoch
{
    u64 epoch = 1;
    // [END-UNIFY 2026-12-27] Incremented ONLY by reset_epoch() (explicit
    // operator fresh arm). Render-thread providers watch this token to drop
    // their per-arm caches without unsynchronised cross-thread writes.
    u64 reset_serial = 0;
    owner_state state = owner_state::pending;
    u8 src = 0;
    u64 instance = 0;
    unsigned render_w = 0, render_h = 0;
    unsigned display_w = 0, display_h = 0;
    // Source of the publication that last closed an epoch. It survives
    // clear_owner() and begin_epoch() until the next accepted bind, so within
    // an epoch a rejected contender is not forgotten. reset_epoch() (explicit
    // operator fresh arm) is a new provider-selection boundary and clears it.
    u8 lost_src = 0;
};

enum class offer_result : u8
{
    accepted_noncontract = 0,
    accepted_bound,
    accepted_same_owner,
    rejected_lost,
    rejected_late_contract,
    rejected_owner_change,
    rejected_instance_change,
    rejected_geometry_change,
    rejected_nonowner_while_bound,
};

struct offer_decision
{
    bool accepted = false;
    offer_result result = offer_result::accepted_noncontract;
    bool newly_bound = false;
    bool became_lost = false;
};

inline bool geometry_changed(owner_epoch &o, unsigned rw, unsigned rh,
                             unsigned dw, unsigned dh)
{
    bool changed = false;
    if (rw != 0 && rh != 0)
    {
        if (o.render_w == 0 || o.render_h == 0) { o.render_w = rw; o.render_h = rh; }
        else if (o.render_w != rw || o.render_h != rh) changed = true;
    }
    if (dw != 0 && dh != 0)
    {
        if (o.display_w == 0 || o.display_h == 0) { o.display_w = dw; o.display_h = dh; }
        else if (o.display_w != dw || o.display_h != dh) changed = true;
    }
    return changed;
}

inline void clear_owner(owner_epoch &o)
{
    o.src = 0;
    o.instance = 0;
    o.render_w = o.render_h = o.display_w = o.display_h = 0;
}

// One publication reaches the table.  A RE Scene publication can bind an
// owner only while following the normal owner rule; the DX11 description tap
// (src=6) is description-only and never binds.  Once an owner is bound,
// another source cannot overwrite its table.
inline offer_decision offer_publication(owner_epoch &o, u8 src, u8 evidence, u64 instance,
                                        unsigned rw = 0, unsigned rh = 0,
                                        unsigned dw = 0, unsigned dh = 0)
{
    offer_decision d{};
    if (o.state == owner_state::lost)
    {
        d.accepted = false;
        d.result = offer_result::rejected_lost;
        return d;
    }

    const bool declared_guide = (evidence == 1 && is_guide_owner_family(src));
    if (!declared_guide)
    {
        if (o.state == owner_state::bound || o.state == owner_state::lost)
        {
            d.accepted = false;
            d.result = offer_result::rejected_nonowner_while_bound;
            return d;
        }
        d.accepted = true;
        d.result = offer_result::accepted_noncontract;
        return d;
    }

    if (o.state == owner_state::no_contract)
    {
        d.accepted = false;
        d.result = offer_result::rejected_late_contract;
        return d;
    }

    if (o.state == owner_state::pending)
    {
        o.state = owner_state::bound;
        o.lost_src = 0;   // an accepted bind starts a clean owner history
        o.src = src;
        o.instance = instance;
        // First nonzero geometry is the epoch geometry.  Zero is "not stated
        // in this publication", not a geometry of zero.
        (void)geometry_changed(o, rw, rh, dw, dh);
        d.accepted = true;
        d.newly_bound = true;
        d.result = offer_result::accepted_bound;
        return d;
    }

    // bound
    if (src != o.src)
    {
        o.state = owner_state::lost;
        o.lost_src = src;
        d.became_lost = true;
        d.result = offer_result::rejected_owner_change;
        return d;
    }
    if (instance != 0)
    {
        if (o.instance == 0) o.instance = instance;
        else if (o.instance != instance)
        {
            o.state = owner_state::lost;
            o.lost_src = src;
            d.became_lost = true;
            d.result = offer_result::rejected_instance_change;
            return d;
        }
    }
    if (geometry_changed(o, rw, rh, dw, dh))
    {
        o.state = owner_state::lost;
        o.lost_src = src;
        d.became_lost = true;
        d.result = offer_result::rejected_geometry_change;
        return d;
    }
    d.accepted = true;
    d.result = offer_result::accepted_same_owner;
    return d;
}

// Explicit epoch boundary: usually the stream arm request.  A bound owner
// remains the only owner in the new epoch; a lost epoch is cleared so an
// explicit restart can bind a new owner.  A pending epoch stays pending until
// either a publisher binds before the first sealed frame or the producer's
// bounded pending grace expires and lock_no_contract() fixes the route.
// (RE4 normal: the FSR2->DLSS NGX evaluate can arrive ~1 s after stream_request;
// locking pending->no-contract at request wrongly refused that first table.)
inline void begin_epoch(owner_epoch &o)
{
    ++o.epoch;
    if (o.state == owner_state::bound)
    {
        // Same owner, same instance, same geometry.  The publishers will stamp
        // the first accepted table with the new epoch on the next frame.
        return;
    }
    if (o.state == owner_state::lost)
    {
        o.state = owner_state::pending;
        clear_owner(o);
        return;
    }
    if (o.state == owner_state::pending)
    {
        // Keep pending: the arm request is not consumption yet.  The first
        // sealed frame or the producer's explicit pending-grace timeout will
        // lock no-contract if nobody binds before then.
        return;
    }
    // no_contract is already an explicitly decided route; a new request does
    // not reopen it (that needs a fresh process/epoch decision elsewhere).
    if (o.state == owner_state::no_contract)
    {
        clear_owner(o);
        return;
    }
}

// Operator-forced new epoch: unlike begin_epoch(), a bound owner is NOT carried
// across the boundary.  The deliberate re-arm is a fresh start; the next
// accepted declaration must bind again (possibly same source with a new
// instance, possibly a new instance after an in-game upscaler recreate).
inline void reset_epoch(owner_epoch &o, bool new_provider_scope = true)
{
    ++o.epoch;
    o.state = owner_state::pending;
    if (new_provider_scope)
    {
        // Only an explicit ON (the point where the operator commits the new
        // route) opens a new provider-selection scope.  The OFF-side teardown
        // uses false: it retires the stream epoch but keeps Feeder's veto and
        // the ledger's rejected contender for the upcoming ON.
        ++o.reset_serial;
        o.lost_src = 0;
    }
    clear_owner(o);
}

// The first sealed frame settles a pending epoch that never bound an owner.
inline void lock_no_contract(owner_epoch &o, u64 expected_epoch)
{
    if (o.epoch == expected_epoch && o.state == owner_state::pending)
    {
        o.state = owner_state::no_contract;
        clear_owner(o);
    }
}

inline const char *owner_state_name(owner_state s)
{
    switch (s)
    {
    case owner_state::bound: return "bound";
    case owner_state::lost: return "lost";
    case owner_state::no_contract: return "no-contract";
    case owner_state::pending:
    default: return "pending";
    }
}

inline const char *offer_result_name(offer_result r)
{
    switch (r)
    {
    case offer_result::accepted_bound: return "bound";
    case offer_result::accepted_same_owner: return "same-owner";
    case offer_result::accepted_noncontract: return "noncontract";
    case offer_result::rejected_lost: return "owner-lost";
    case offer_result::rejected_late_contract: return "late-contract-after-route-locked";
    case offer_result::rejected_owner_change: return "owner-change";
    case offer_result::rejected_instance_change: return "instance-change";
    case offer_result::rejected_geometry_change: return "geometry-change";
    case offer_result::rejected_nonowner_while_bound: return "nonowner-while-bound";
    default: return "unknown";
    }
}

// A rolling recent window of handles declared by the bound owner.  The memory
// is fixed, but `cap` is NOT a lifetime/session budget: once full, the oldest
// handle is evicted and a newly declared handle is always admitted.  This is
// the read/write ownership that resource-recreating menus need; a genuinely
// old handle outside the recent window is still rejected as foreign.
struct handle_set
{
    // [CP-MENU-ROLL 2026-12-24] CP2077 rotates the declared depth handle on
    // every menu open/close (one run: >100 pointer changes in a long session).
    // The old append-only cap=8 (later a temporary 256) was a lifetime budget
    // per epoch; once full, new handles were refused forever until a new arm.
    // A rolling window has no such budget: current fresh tables always fit,
    // while the bounded memory still rejects ancient/foreign handles.
    static constexpr unsigned cap = 32;
    u64 h[cap] = {};
    unsigned n = 0;
    unsigned next = 0;

    void clear() { n = 0; next = 0; for (unsigned i = 0; i < cap; ++i) h[i] = 0; }
    bool contains(u64 v) const
    {
        if (v == 0) return false;
        for (unsigned i = 0; i < n; ++i) if (h[i] == v) return true;
        return false;
    }
    // Always admits a newly declared nonzero handle; when the recent window is
    // full the oldest entry is replaced.  Return value is retained for callers
    // that treated "false = full" historically, but is always true now.
    bool add(u64 v)
    {
        if (v == 0 || contains(v)) return true;
        h[next] = v;
        next = (next + 1u) % cap;
        if (n < cap) ++n;
        return true;
    }
};

enum class guide_reason : u8
{
    none = 0,
    complete,
    no_contract_route,
    owner_lost,
    no_fresh_owner_table,
    depth_absent,
    mv_absent,
    depth_copy_missing,
    depth_handle_not_owned,
    mv_copy_missing,
    mv_route_not_contract,
    mv_handle_not_owned,
};

inline const char *guide_reason_name(guide_reason r)
{
    switch (r)
    {
    case guide_reason::complete: return "complete";
    case guide_reason::no_contract_route: return "no-contract-route";
    case guide_reason::owner_lost: return "owner-lost";
    case guide_reason::no_fresh_owner_table: return "no-fresh-owner-table";
    case guide_reason::depth_absent: return "depth-absent";
    case guide_reason::mv_absent: return "mv-absent";
    case guide_reason::depth_copy_missing: return "depth-copy-missing";
    case guide_reason::depth_handle_not_owned: return "depth-handle-not-owned";
    case guide_reason::mv_copy_missing: return "mv-copy-missing";
    case guide_reason::mv_route_not_contract: return "mv-route-not-contract";
    case guide_reason::mv_handle_not_owned: return "mv-handle-not-owned";
    default: return "none";
    }
}

struct guide_inputs
{
    bool contract_route = false;     // owner bound or lost in this epoch
    bool owner_bound = false;        // bound (not lost)
    bool fresh_table = false;        // accepted owner publication for this seal
    bool have_depth = false;         // latest owner table declares a nonzero depth
    bool have_mvec = false;          // latest owner table declares a nonzero mvec
    bool depth_copy_landed = false;  // declared depth callback actually landed
    bool depth_handle_owned = false; // landed handle belongs to the owner's declared set
    bool mv_copy_landed = false;     // lane has a real MV writer this slot
    bool mv_route_contract = false;  // direct declared / barrier / tail, not tap/carry/extract
    bool mv_handle_owned = false;    // landed handle belongs to the owner's declared set
};

struct guide_decision
{
    bool complete = false;
    guide_reason reason = guide_reason::none;
};

// The single commit rule.  If any required half is absent, refused, from the
// wrong route or from a handle outside the owner's set, the whole pair is
// absent.  There is no per-field fallback and no partial commit.
inline guide_decision decide_guides(const guide_inputs &in)
{
    guide_decision d{};
    if (!in.contract_route)
    {
        d.reason = guide_reason::no_contract_route;
        return d;
    }
    if (!in.owner_bound) { d.reason = guide_reason::owner_lost; return d; }
    if (!in.fresh_table) { d.reason = guide_reason::no_fresh_owner_table; return d; }
    if (!in.have_depth) { d.reason = guide_reason::depth_absent; return d; }
    if (!in.have_mvec) { d.reason = guide_reason::mv_absent; return d; }
    if (!in.depth_copy_landed) { d.reason = guide_reason::depth_copy_missing; return d; }
    if (!in.depth_handle_owned) { d.reason = guide_reason::depth_handle_not_owned; return d; }
    if (!in.mv_copy_landed) { d.reason = guide_reason::mv_copy_missing; return d; }
    if (!in.mv_route_contract) { d.reason = guide_reason::mv_route_not_contract; return d; }
    if (!in.mv_handle_owned) { d.reason = guide_reason::mv_handle_not_owned; return d; }
    d.complete = true;
    d.reason = guide_reason::complete;
    return d;
}

// ARMED consumer gate (2026-12-25).  This is evaluated by the bridge thread
// on the seal that has just crossed the adapter, BEFORE it permits any NR or
// XFG work for this arm.  It is deliberately stricter than the producer-side
// "an owner is bound and a handle was seen" sizing check:
//   * the seal must belong to the current explicit epoch;
//   * the live owner must still be bound to the same source;
//   * the producer must have stamped LEDGER_CONTRACT|LEDGER_COMPLETE without
//     LEDGER_LOST, with nonzero committed handles;
//   * both required guides must be valid and came from the owner routes.
// A first frame with a fresh table but a missing depth copy (the VODKA
// 9C1FF f=1 shape) is therefore not arm-ready.
struct consumer_seal_view
{
    bool strict_contract = false;
    bool rearm_idle = false;
    bool epoch_current = false;
    bool owner_bound_current = false;
    bool geometry_current = false;
    bool ledger_contract = false;
    bool ledger_complete = false;
    bool ledger_lost = false;
    bool depth_valid = false;
    bool mvec_valid = false;
    unsigned depth_origin = 0u;   // 1 = owner declaration
    unsigned mvec_origin = 0u;    // 1 = owner copy, 2 = owner tail
    u64 commit = 0ull;
    u64 depth_handle = 0ull;
    u64 mvec_handle = 0ull;
};

inline bool consumer_pair_ready(const consumer_seal_view &v)
{
    // The explicit legacy/no-contract route keeps its shipped gate.
    if (!v.strict_contract) return true;
    if (!v.rearm_idle || !v.epoch_current || !v.owner_bound_current || !v.geometry_current) return false;
    if (!v.ledger_contract || !v.ledger_complete || v.ledger_lost) return false;
    if (v.commit == 0ull || v.depth_handle == 0ull || v.mvec_handle == 0ull) return false;
    if (!v.depth_valid || !v.mvec_valid) return false;
    if (v.depth_origin != 1u) return false;
    if (v.mvec_origin != 1u && v.mvec_origin != 2u) return false;
    return true;
}

} // namespace contract
} // namespace mgpu
