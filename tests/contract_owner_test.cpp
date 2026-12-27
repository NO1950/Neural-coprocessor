// CPU-only regression for the contract owner / epoch / guide-pair rule.
// Build: cl /std:c++17 /EHsc /I src tests\contract_owner_test.cpp
// The runtime fault-injection key is separate: ContractFault=depth|mv in
// mgpu.ini (read at arm) omits that declared field before the seal.

#include "contract_owner.hpp"

#include <cstdio>
#include <cstdlib>

using namespace mgpu::contract;

static unsigned g_checks = 0;
static unsigned g_failed = 0;

static void check(bool ok, const char *what, int line)
{
    ++g_checks;
    if (!ok)
    {
        ++g_failed;
        std::printf("FAIL line %d: %s\n", line, what);
    }
}

#define CHECK(x) check((x), #x, __LINE__)

static guide_inputs complete_inputs()
{
    guide_inputs i{};
    i.contract_route = true;
    i.owner_bound = true;
    i.fresh_table = true;
    i.have_depth = true;
    i.have_mvec = true;
    i.depth_copy_landed = true;
    i.depth_handle_owned = true;
    i.mv_copy_landed = true;
    i.mv_route_contract = true;
    i.mv_handle_owned = true;
    return i;
}

static consumer_seal_view complete_consumer_view()
{
    consumer_seal_view v{};
    v.strict_contract = true;
    v.rearm_idle = true;
    v.epoch_current = true;
    v.owner_bound_current = true;
    v.geometry_current = true;
    v.ledger_contract = true;
    v.ledger_complete = true;
    v.depth_valid = true;
    v.mvec_valid = true;
    v.depth_origin = 1u;
    v.mvec_origin = 1u;
    v.commit = 7ull;
    v.depth_handle = 0x1111ull;
    v.mvec_handle = 0x2222ull;
    return v;
}

static void test_consumer_pair_ready()
{
    // The real 9C1FF f=1 shape: table fresh + real MV land, but the declared
    // depth copy has not landed.  The old STABLE_NEED=1 shortcut armed here;
    // the consumer gate must refuse it.
    consumer_seal_view v = complete_consumer_view();
    v.depth_valid = false;
    v.depth_handle = 0ull;
    v.depth_origin = 0u;
    CHECK(!consumer_pair_ready(v));

    v = complete_consumer_view();
    CHECK(consumer_pair_ready(v));

    // A tail on the owner MV route is accepted (the old VODKA shape), but a
    // carry/tap/none is not a complete contract pair.
    v = complete_consumer_view();
    v.mvec_origin = 2u;
    CHECK(consumer_pair_ready(v));
    v.mvec_origin = 3u;
    CHECK(!consumer_pair_ready(v));
    v.mvec_origin = 4u;
    CHECK(!consumer_pair_ready(v));
    v = complete_consumer_view();
    v.depth_origin = 2u;
    CHECK(!consumer_pair_ready(v));

    // Missing owner/epoch/live state, or a withheld/lost ledger, blocks it.
    v = complete_consumer_view();
    v.rearm_idle = false;
    CHECK(!consumer_pair_ready(v));
    v = complete_consumer_view();
    v.epoch_current = false;
    CHECK(!consumer_pair_ready(v));
    v = complete_consumer_view();
    v.owner_bound_current = false;
    CHECK(!consumer_pair_ready(v));
    v = complete_consumer_view();
    v.geometry_current = false;
    CHECK(!consumer_pair_ready(v));
    v = complete_consumer_view();
    v.ledger_contract = false;
    CHECK(!consumer_pair_ready(v));
    v = complete_consumer_view();
    v.ledger_complete = false;
    CHECK(!consumer_pair_ready(v));
    v = complete_consumer_view();
    v.ledger_lost = true;
    CHECK(!consumer_pair_ready(v));

    // Valid bits alone are not enough: the committed pair and both actual
    // handles must be present.
    v = complete_consumer_view();
    v.depth_valid = false;
    CHECK(!consumer_pair_ready(v));
    v = complete_consumer_view();
    v.mvec_valid = false;
    CHECK(!consumer_pair_ready(v));
    v = complete_consumer_view();
    v.commit = 0ull;
    CHECK(!consumer_pair_ready(v));
    v = complete_consumer_view();
    v.depth_handle = 0ull;
    CHECK(!consumer_pair_ready(v));
    v = complete_consumer_view();
    v.mvec_handle = 0ull;
    CHECK(!consumer_pair_ready(v));

    // Explicit legacy configuration keeps the old path unfiltered by this gate.
    v = consumer_seal_view{};
    CHECK(consumer_pair_ready(v));
}

static void test_owner_binding_and_epochs()
{
    owner_epoch o{};
    CHECK(o.epoch == 1);
    CHECK(o.state == owner_state::pending);

    // A non-guide description source does not bind.
    offer_decision d = offer_publication(o, SRC_DX11_TAP, 3, 0, 1920, 1080, 1920, 1080);
    CHECK(d.accepted);
    CHECK(d.result == offer_result::accepted_noncontract);
    CHECK(o.state == owner_state::pending);

    // First declared guide owner binds and latches geometry/instance.
    d = offer_publication(o, SRC_NGX, 1, 0x1001, 3840, 2160, 3840, 2160);
    CHECK(d.accepted);
    CHECK(d.newly_bound);
    CHECK(o.state == owner_state::bound);
    CHECK(o.src == SRC_NGX);
    CHECK(o.instance == 0x1001);

    // Same owner, same instance, same geometry is one contract.
    d = offer_publication(o, SRC_NGX, 1, 0x1001, 3840, 2160, 3840, 2160);
    CHECK(d.accepted);
    CHECK(d.result == offer_result::accepted_same_owner);
    CHECK(!d.newly_bound);

    // Another source cannot take the table while bound: epoch becomes lost.
    d = offer_publication(o, SRC_FFX, 1, 0x2002, 3840, 2160, 3840, 3840);
    CHECK(!d.accepted);
    CHECK(d.became_lost);
    CHECK(d.result == offer_result::rejected_owner_change);
    CHECK(o.state == owner_state::lost);

    // Lost is sticky: even the old owner and the would-be new owner are refused.
    d = offer_publication(o, SRC_NGX, 1, 0x1001, 3840, 2160, 3840, 2160);
    CHECK(!d.accepted && d.result == offer_result::rejected_lost);
    d = offer_publication(o, SRC_FFX, 1, 0x2002, 3840, 2160, 3840, 3840);
    CHECK(!d.accepted && d.result == offer_result::rejected_lost);

    // Explicit new epoch clears lost; only then can the new owner bind.
    const u64 before = o.epoch;
    begin_epoch(o);
    CHECK(o.epoch == before + 1);
    CHECK(o.state == owner_state::pending);
    d = offer_publication(o, SRC_FFX, 1, 0x2002, 3840, 2160, 3840, 3840);
    CHECK(d.accepted && d.newly_bound);
    CHECK(o.src == SRC_FFX && o.state == owner_state::bound);
}

static void test_instance_and_geometry_faults()
{
    owner_epoch o{};
    offer_decision d = offer_publication(o, SRC_NGX, 1, 0x1001, 2560, 1440, 3840, 2160);
    CHECK(d.accepted && o.state == owner_state::bound);

    // Same-size double buffer / handle change is not an instance change.
    d = offer_publication(o, SRC_NGX, 1, 0x1001, 2560, 1440, 3840, 2160);
    CHECK(d.accepted);

    // A rebuilt feature/context has a new instance key: explicit restart.
    d = offer_publication(o, SRC_NGX, 1, 0x1002, 2560, 1440, 3840, 2160);
    CHECK(!d.accepted && d.became_lost);
    CHECK(d.result == offer_result::rejected_instance_change);

    owner_epoch r{};
    d = offer_publication(r, SRC_FFX, 1, 0x55, 2560, 1440, 3840, 2160);
    CHECK(d.accepted);
    // Resolution change is a different epoch, not a new contract silently.
    d = offer_publication(r, SRC_FFX, 1, 0x55, 1920, 1080, 3840, 2160);
    CHECK(!d.accepted && d.became_lost);
    CHECK(d.result == offer_result::rejected_geometry_change);
    CHECK(r.state == owner_state::lost);
    // Even the old geometry is refused in the lost epoch until an explicit new epoch.
    d = offer_publication(r, SRC_FFX, 1, 0x55, 2560, 1440, 3840, 2160);
    CHECK(!d.accepted && d.result == offer_result::rejected_lost);
    begin_epoch(r);
    d = offer_publication(r, SRC_FFX, 1, 0x55, 1920, 1080, 3840, 2160);
    CHECK(d.accepted && d.newly_bound);
    CHECK(r.render_w == 1920 && r.render_h == 1080);

    // A description-only publication is refused while an owner owns the table.
    d = offer_publication(r, SRC_DX11_TAP, 3, 0x77, 1920, 1080, 3840, 2160);
    CHECK(!d.accepted && d.result == offer_result::rejected_nonowner_while_bound);
    CHECK(r.state == owner_state::bound);

    // RE Scene is a guide owner while its own feed is the active route
    // (R139c copies depth/MV); another owner cannot take it over.
    owner_epoch a3{};
    d = offer_publication(a3, SRC_RE_SCENE, 1, 0x77, 2560, 1440, 3840, 2160);
    CHECK(d.accepted && d.newly_bound && a3.state == owner_state::bound);
    CHECK(a3.src == SRC_RE_SCENE);
    d = offer_publication(a3, SRC_NGX, 1, 0x78, 2560, 1440, 3840, 2160);
    CHECK(!d.accepted && d.became_lost);
    CHECK(d.result == offer_result::rejected_owner_change);
}

static void test_no_contract_route_and_late_contract()
{
    owner_epoch o{};
    begin_epoch(o); // arm request with no prior contract: stays pending (not consumption yet)
    CHECK(o.state == owner_state::pending);
    // The first sealed frame (or the producer's pending-grace timeout) locks no-contract.
    lock_no_contract(o, o.epoch);
    CHECK(o.state == owner_state::no_contract);
    offer_decision d = offer_publication(o, SRC_DX11_TAP, 3, 0, 1920, 1080, 1920, 1080);
    CHECK(d.accepted && d.result == offer_result::accepted_noncontract);
    // A contract appearing after the no-contract epoch was locked cannot bind.
    d = offer_publication(o, SRC_NGX, 1, 0x1234, 1920, 1080, 1920, 1080);
    CHECK(!d.accepted && d.result == offer_result::rejected_late_contract);
    CHECK(o.state == owner_state::no_contract);
    CHECK(o.src == 0);

    // Pending epoch locks on its first sealed frame if no owner has bound.
    owner_epoch p{};
    lock_no_contract(p, p.epoch);
    CHECK(p.state == owner_state::no_contract);
    d = offer_publication(p, SRC_FFX, 1, 0x9999, 2560, 1440, 3840, 2160);
    CHECK(!d.accepted && d.result == offer_result::rejected_late_contract);
    // A stale epoch argument cannot lock a different epoch.
    owner_epoch q{};
    lock_no_contract(q, q.epoch + 1);
    CHECK(q.state == owner_state::pending);

    // A previously bound owner is carried across an explicit arm epoch.
    owner_epoch b{};
    d = offer_publication(b, SRC_NGX, 1, 0x1111, 2560, 1440, 3840, 2160);
    CHECK(d.accepted);
    begin_epoch(b);
    CHECK(b.state == owner_state::bound && b.src == SRC_NGX && b.instance == 0x1111);
    d = offer_publication(b, SRC_NGX, 1, 0x1111, 2560, 1440, 3840, 2160);
    CHECK(d.accepted && d.result == offer_result::accepted_same_owner);
}

static void test_guide_pair_commit()
{
    guide_decision d = decide_guides(complete_inputs());
    CHECK(d.complete && d.reason == guide_reason::complete);

    // A no-contract epoch is a different route, never a pair verdict.
    guide_inputs i = complete_inputs();
    i.contract_route = false;
    d = decide_guides(i);
    CHECK(!d.complete && d.reason == guide_reason::no_contract_route);

    // Fault injection 1: contract has no depth declaration this frame.
    i = complete_inputs();
    i.have_depth = false;
    d = decide_guides(i);
    CHECK(!d.complete && d.reason == guide_reason::depth_absent);
    i = complete_inputs();
    i.have_depth = false;
    i.depth_copy_landed = false;
    i.depth_handle_owned = false;
    d = decide_guides(i);
    CHECK(!d.complete && d.reason == guide_reason::depth_absent);

    // Fault injection 2: contract has no MV declaration this frame.
    i = complete_inputs();
    i.have_mvec = false;
    d = decide_guides(i);
    CHECK(!d.complete && d.reason == guide_reason::mv_absent);

    // Contract declarations exist, but the depth copy did not land / handle
    // was outside the owner's set.  The landed MV must not be committed.
    i = complete_inputs();
    i.depth_copy_landed = false;
    d = decide_guides(i);
    CHECK(!d.complete && d.reason == guide_reason::depth_copy_missing);
    i = complete_inputs();
    i.depth_handle_owned = false;
    d = decide_guides(i);
    CHECK(!d.complete && d.reason == guide_reason::depth_handle_not_owned);

    // Symmetric MV failures.
    i = complete_inputs();
    i.mv_copy_landed = false;
    d = decide_guides(i);
    CHECK(!d.complete && d.reason == guide_reason::mv_copy_missing);
    i = complete_inputs();
    i.mv_route_contract = false;
    d = decide_guides(i);
    CHECK(!d.complete && d.reason == guide_reason::mv_route_not_contract);
    i = complete_inputs();
    i.mv_handle_owned = false;
    d = decide_guides(i);
    CHECK(!d.complete && d.reason == guide_reason::mv_handle_not_owned);

    // Stale/absent table and lost owner have their own names, and both fail closed.
    i = complete_inputs();
    i.fresh_table = false;
    d = decide_guides(i);
    CHECK(!d.complete && d.reason == guide_reason::no_fresh_owner_table);
    i = complete_inputs();
    i.owner_bound = false;
    d = decide_guides(i);
    CHECK(!d.complete && d.reason == guide_reason::owner_lost);
}

static void test_handle_set()
{
    handle_set s{};
    const u64 a = 0x2e0cfc79a20ull;
    const u64 b = 0x2e0cfc8d160ull;
    CHECK(!s.contains(a));
    CHECK(s.add(a) && s.add(a));
    CHECK(s.n == 1 && s.contains(a));

    // Double-declared MV handles from one contract: both are legal, and
    // alternating them does not look like a source change.
    CHECK(s.add(b) && s.n == 2);
    for (int i = 0; i < 10; ++i)
        CHECK(s.contains((i & 1) ? b : a));
    CHECK(!s.add(0) || !s.contains(0));

    // [CP-MENU-ROLL 2026-12-24] The set is a rolling recent window, not a
    // lifetime budget: menu/resource churn can exceed cap repeatedly.
    handle_set rolling{};
    for (unsigned i = 0; i < handle_set::cap; ++i)
    {
        CHECK(rolling.add(0x100ull + i));
    }
    CHECK(rolling.n == handle_set::cap && rolling.contains(0x100ull));
    CHECK(rolling.add(0x999ull));                 // full, but admitted by evicting oldest
    CHECK(rolling.n == handle_set::cap && rolling.contains(0x999ull));
    CHECK(!rolling.contains(0x100ull));           // oldest left the recent window
    for (unsigned i = 0; i < handle_set::cap * 8u; ++i)
        CHECK(rolling.add(0x2000ull + i));          // far beyond old cap=8/256: unlimited churn
    CHECK(rolling.n == handle_set::cap &&
          rolling.contains(0x2000ull + handle_set::cap * 8u - 1u));
    CHECK(!rolling.contains(0x2000ull));           // ancient handle rejected, memory bounded
    rolling.clear();
    CHECK(rolling.n == 0 && !rolling.contains(0x100ull));
}

static void test_startup_recreate_sequence()
{
    // Reproduce the observed FF7 shape without any title names: a startup
    // loading-size contract is recreated at gameplay size before arm.
    owner_epoch o{};
    offer_decision d = offer_publication(o, SRC_NGX, 1, 0x1001, 853, 480, 1280, 720);
    CHECK(d.accepted && o.state == owner_state::bound);
    // Old geometry/instance is closed, not silently re-used.
    d = offer_publication(o, SRC_NGX, 1, 0x1002, 2560, 1440, 3840, 2160);
    CHECK(!d.accepted && d.became_lost);
    guide_inputs gi = complete_inputs();
    gi.owner_bound = false;
    CHECK(decide_guides(gi).reason == guide_reason::owner_lost);

    // The explicit request-time epoch boundary clears lost and waits for a
    // fresh binding; after it binds, the old instance/geometry is closed.
    begin_epoch(o);
    CHECK(o.state == owner_state::pending);
    d = offer_publication(o, SRC_NGX, 1, 0x1002, 2560, 1440, 3840, 2160);
    CHECK(d.accepted && d.newly_bound && o.instance == 0x1002);
    CHECK(o.state == owner_state::bound);
    d = offer_publication(o, SRC_NGX, 1, 0x1001, 853, 480, 1280, 720);
    CHECK(!d.accepted && d.became_lost); // old instance/geometry is never accepted after the new bind
}

static void test_operator_reset_epoch()
{
    // [REARM 2026-12-24] A manual re-arm cannot reuse begin_epoch()'s
    // carry-a-bound-owner shortcut: the old upstream instance must be dropped
    // explicitly so the next accepted declaration can be the replacement.
    owner_epoch o{};
    offer_decision d = offer_publication(o, SRC_NGX, 1, 0x2001, 2560, 1440, 3840, 2160);
    CHECK(d.accepted && o.state == owner_state::bound);
    const unsigned long long old_epoch = o.epoch;
    reset_epoch(o);
    CHECK(o.epoch == old_epoch + 1ull);
    CHECK(o.state == owner_state::pending);
    CHECK(o.instance == 0ull);
    // A fresh binding is accepted with the new epoch; a different instance is
    // allowed now, because the old owner was deliberately dropped.
    d = offer_publication(o, SRC_NGX, 1, 0x2002, 1920, 1080, 3840, 2160);
    CHECK(d.accepted && d.newly_bound && o.instance == 0x2002);
    CHECK(o.state == owner_state::bound);
    // It also clears a sticky lost state (no contract re-open by begin_epoch).
    d = offer_publication(o, SRC_NGX, 1, 0x2003, 1920, 1080, 3840, 2160);
    CHECK(!d.accepted && d.became_lost && o.state == owner_state::lost);
    reset_epoch(o);
    CHECK(o.state == owner_state::pending && o.instance == 0ull);
    d = offer_publication(o, SRC_NGX, 1, 0x2004, 1280, 720, 3840, 2160);
    CHECK(d.accepted && d.newly_bound && o.instance == 0x2004);

    // [END-UNIFY 2026-12-27] OFF-side reset retires the stream epoch but is
    // NOT a new provider-selection scope.  The native contender remains the
    // veto and reset_serial does not move until an explicit ON reset.
    d = offer_publication(o, SRC_FEEDER, 1, 0x4631ull, 1920, 1080, 1920, 1080);
    CHECK(!d.accepted && d.became_lost && o.lost_src == SRC_FEEDER);
    reset_epoch(o, true);   // reopen, then let native bind
    d = offer_publication(o, SRC_NGX, 1, 0x2005, 1280, 720, 3840, 2160);
    CHECK(d.accepted && d.newly_bound);
    d = offer_publication(o, SRC_NGX, 1, 0x2006, 1280, 720, 3840, 2160);
    CHECK(!d.accepted && o.state == owner_state::lost && o.lost_src == SRC_NGX);
    const u64 serial_before_off = o.reset_serial;
    reset_epoch(o, false);
    CHECK(o.state == owner_state::pending);
    CHECK(o.reset_serial == serial_before_off);   // unchanged
    CHECK(o.lost_src == SRC_NGX);                // veto kept through OFF
    const u64 epoch_after_off = o.epoch;
    reset_epoch(o, true);
    CHECK(o.epoch == epoch_after_off + 1ull);
    CHECK(o.reset_serial == serial_before_off + 1ull);
    CHECK(o.lost_src == 0);
}

static void test_feeder_provider_owner()
{
    // [FEEDER 2026-12-24] src=8 is a real guide owner family member, but it
    // follows the same single-owner rule as every other publisher: no priority
    // switch, no automatic yield inside an epoch.
    CHECK(is_guide_owner_family(SRC_FEEDER));
    CHECK(!is_guide_owner_family(SRC_DX11_TAP));
    {
        owner_epoch o{};
        offer_decision d = offer_publication(o, SRC_FEEDER, 1, 0x4631ull, 1920, 1080, 1920, 1080);
        CHECK(d.accepted && d.newly_bound);
        CHECK(o.state == owner_state::bound && o.src == SRC_FEEDER);
        CHECK(o.instance == 0x4631ull && o.render_w == 1920 && o.render_h == 1080);
        d = offer_publication(o, SRC_FEEDER, 1, 0x4631ull, 1920, 1080, 1920, 1080);
        CHECK(d.accepted && d.result == offer_result::accepted_same_owner);
        // A native NGX publisher arriving later cannot be silently accepted,
        // and SRC_FEEDER is not given an unwritten "yield" shortcut here:
        // admission must have prevented this bind in the first place.
        d = offer_publication(o, SRC_NGX, 1, 0x9001ull, 1920, 1080, 1920, 1080);
        CHECK(!d.accepted && d.became_lost && d.result == offer_result::rejected_owner_change);
        CHECK(o.state == owner_state::lost);
        CHECK(o.src == SRC_FEEDER);       // the old owner is kept for the loss log
        CHECK(o.lost_src == SRC_NGX);     // and the rejected contender is recorded

        // [END-UNIFY 2026-12-27] Within an epoch the native contender is
        // remembered in lost_src.  An explicit operator reset is a new provider
        // selection epoch: it clears the rejected contender and advances the
        // render-thread-visible token, so Feeder may become the fallback for
        // the NEXT arm when the game no longer produces a native contract.
        const u64 serial_before_reset = o.reset_serial;
        reset_epoch(o);
        CHECK(o.state == owner_state::pending);
        CHECK(o.reset_serial == serial_before_reset + 1ull);
        CHECK(o.lost_src == 0);
        d = offer_publication(o, SRC_FEEDER, 1, 0x4631ull, 1920, 1080, 1920, 1080);
        CHECK(d.accepted && d.newly_bound);
        CHECK(o.lost_src == 0);
        // A new epoch with native evidence still prefers native; an explicit
        // reset does not give Feeder priority over a native publisher.
        reset_epoch(o);
        d = offer_publication(o, SRC_NGX, 1, 0x9002ull, 1920, 1080, 1920, 1080);
        CHECK(d.accepted && d.newly_bound && o.src == SRC_NGX);
    }
    {
        owner_epoch o{};
        offer_decision d = offer_publication(o, SRC_NGX, 1, 0x9001ull, 1920, 1080, 1920, 1080);
        CHECK(d.accepted && o.state == owner_state::bound);
        d = offer_publication(o, SRC_FEEDER, 1, 0x4631ull, 1920, 1080, 1920, 1080);
        CHECK(!d.accepted && d.became_lost);
        CHECK(o.lost_src == SRC_FEEDER);
        CHECK(o.state == owner_state::lost);
    }
    {
        // Same-owner instance change (Feeder's carrier/guide generation) is a
        // loss too, but it must not be mistaken for a native contender.
        owner_epoch o{};
        offer_decision d = offer_publication(o, SRC_FEEDER, 1, 1ull, 1920, 1080, 1920, 1080);
        CHECK(d.accepted && d.newly_bound);
        d = offer_publication(o, SRC_FEEDER, 1, 2ull, 1920, 1080, 1920, 1080);
        CHECK(!d.accepted && d.became_lost && d.result == offer_result::rejected_instance_change);
        CHECK(o.lost_src == SRC_FEEDER);
    }
}

int main()
{
    if (std::getenv("MGPU_CONTRACT_TEST_FAULT") != nullptr)
    {
        std::printf("contract owner regression [fault injection]: MGPU_CONTRACT_TEST_FAULT was set\n");
        return 1;
    }

    test_owner_binding_and_epochs();
    test_instance_and_geometry_faults();
    test_no_contract_route_and_late_contract();
    test_guide_pair_commit();
    test_handle_set();
    test_startup_recreate_sequence();
    test_operator_reset_epoch();
    test_feeder_provider_owner();
    test_consumer_pair_ready();

    if (g_failed != 0)
    {
        std::printf("contract owner regression: FAIL (%u of %u checks failed)\n", g_failed, g_checks);
        return 1;
    }
    std::printf("contract owner regression: PASS (%u checks)\n", g_checks);
    return 0;
}
