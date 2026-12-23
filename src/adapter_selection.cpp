// MGPU Bridge - pure adapter-choice policy (T2).
#include "adapter_selection.hpp"

namespace mgpu::adapter
{
namespace
{
    bool luid_eq(const LUID &a, const LUID &b)
    {
        return a.LowPart == b.LowPart && a.HighPart == b.HighPart;
    }

    bool nr_eligible(const choice_input &e)
    {
        return !e.software && e.neural_capable && e.proof == pci_proof::verified;
    }
}

choice_result choose_adapter(const choice_input *entries, std::size_t count,
                             LUID game_luid, const selection_override *override_request)
{
    choice_result out;
    if (entries == nullptr && count != 0)
    {
        out.why = refusal::bad_input;
        return out;
    }

    std::size_t render = static_cast<std::size_t>(-1);
    std::size_t render_matches = 0;
    for (std::size_t i = 0; i < count; ++i)
    {
        if (!luid_eq(entries[i].luid, game_luid))
            continue;
        render = i;
        ++render_matches;
    }

    if (render_matches == 0)
    {
        out.why = refusal::game_luid_missing;
        return out;
    }
    out.game_luid_found = true;
    if (render_matches != 1)
    {
        out.why = refusal::game_luid_not_unique;
        return out;
    }

    const choice_input &r = entries[render];
    if (r.software || r.proof != pci_proof::verified)
    {
        out.why = refusal::render_not_physical;
        return out;
    }
    out.render_physical = true;

    const bool manual = override_request != nullptr && override_request->enabled;
    out.manual = manual;
    if (manual)
    {
        if (!override_request->has_nr)
        {
            out.why = refusal::request_missing_nr;
            return out;
        }
        if (override_request->has_render && override_request->render != r.address)
        {
            out.why = refusal::render_mismatch;
            return out;
        }
    }

    // Cross-adapter MGPU needs a DIFFERENT physical card. Equal BDF excludes a
    // second DXGI row describing the same card even if its LUID is different.
    std::size_t nr_pick = static_cast<std::size_t>(-1);
    std::size_t nr_matches = 0;
    for (std::size_t i = 0; i < count; ++i)
    {
        if (i == render)
            continue;
        const choice_input &e = entries[i];
        if (!nr_eligible(e) || e.address == r.address)
            continue;

        ++out.nr_candidates;
        if (manual && e.address == override_request->nr)
        {
            nr_pick = i;
            ++nr_matches;
        }
    }
    out.nr_matches = nr_matches;

    if (manual)
    {
        if (nr_matches == 0)
        {
            out.why = refusal::nr_request_missing;
            return out;
        }
        if (nr_matches != 1)
        {
            out.why = refusal::nr_request_ambiguous;
            return out;
        }
        out.valid = true;
        out.by = decision::manual;
        out.selected_index = nr_pick;
        return out;
    }

    if (out.nr_candidates == 0)
    {
        out.why = refusal::nr_missing;
        return out;
    }
    if (out.nr_candidates != 1)
    {
        out.why = refusal::nr_ambiguous;
        return out;
    }

    for (std::size_t i = 0; i < count; ++i)
    {
        if (i == render || !nr_eligible(entries[i]) || entries[i].address == r.address)
            continue;
        nr_pick = i;
        break;
    }
    out.valid = true;
    out.by = decision::automatic;
    out.selected_index = nr_pick;
    return out;
}
}
