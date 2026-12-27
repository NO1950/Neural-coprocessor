// MGPU Bridge - adapter-choice policy (T2), CPU-only.
//
// The policy has two facts to work with:
//   1. the game's real render device, identified by its DXGI LUID;
//   2. where each adapter sits in the kernel's PCI address space.
//
// Automatic mode accepts the game only when its render row has a verified PCI
// address (adapter.cpp resolves a display-alias row to that address through
// KMTQAITYPE_ADAPTERADDRESS_RENDER before it reaches this policy), then selects
// the only other verified physical NVIDIA adapter. Display wiring, output
// counts, names, SubSystem ids and video memory do not participate. Unknown is
// not physical.
//
// A launcher may opt in to a manual choice. This is deliberately a request
// passed IN to the policy, not another decision layer inside it. The caller
// supplies the request from mgpu.selection.ini; absent or disabled means the
// automatic rule above. A manual request never relaxes the physical/identity
// requirements, and a miss or duplicate match refuses instead of falling back.
#pragma once

#include <windows.h>
#include <cstddef>

namespace mgpu::adapter
{
    struct pci_address
    {
        unsigned bus = 0;
        unsigned device = 0;
        unsigned function = 0;
    };

    inline bool operator==(const pci_address &a, const pci_address &b)
    {
        return a.bus == b.bus && a.device == b.device && a.function == b.function;
    }

    inline bool operator!=(const pci_address &a, const pci_address &b)
    {
        return !(a == b);
    }

    // The kernel answer is three-state. Only `verified` may identify a GPU;
    // a failed query and the all-ones "no PCI bus" answer are never merged.
    enum class pci_proof
    {
        unknown = 0,   // D3DKMT open/query failed: nothing proved
        absent,        // query succeeded and reported the all-ones sentinel
        verified,      // query succeeded and returned a PCI bus/device/function
    };

    struct choice_input
    {
        LUID luid{};
        bool software = false;

        // The current MGPU neural backend needs NVIDIA. This is a vendor class,
        // not a runtime CreateFeature capability probe.
        bool neural_capable = true;

        pci_proof proof = pci_proof::unknown;
        pci_address address{};
    };

    // Optional launcher-facing request. `enabled == false` is the default and
    // selects the automatic rule. When enabled, `nr` is required and names a
    // verified physical NVIDIA adapter by PCI BDF. `render` is optional: if
    // supplied, the actual game adapter must match it or the request refuses.
    struct selection_override
    {
        bool enabled = false;
        bool has_render = false;
        pci_address render{};
        bool has_nr = false;
        pci_address nr{};
    };

    enum class decision
    {
        none = 0,
        automatic,
        manual,
    };

    enum class refusal
    {
        none = 0,
        bad_input,
        game_luid_missing,
        game_luid_not_unique,
        render_not_physical,
        request_missing_nr,
        render_mismatch,
        nr_missing,
        nr_ambiguous,
        nr_request_missing,
        nr_request_ambiguous,
    };

    struct choice_result
    {
        bool valid = false;
        bool game_luid_found = false;
        bool render_physical = false;
        bool manual = false;
        decision by = decision::none;
        refusal why = refusal::none;
        std::size_t selected_index = static_cast<std::size_t>(-1);

        // Diagnostics for the one [T2p] decision line. `nr_candidates` counts
        // all other physical NVIDIA adapters; `nr_matches` narrows those to a
        // manual request when one is enabled.
        std::size_t nr_candidates = 0;
        std::size_t nr_matches = 0;
    };

    // `override_request` may be null. A supplied request with enabled=false is
    // exactly the automatic path; there is no fallback from manual to auto.
    choice_result choose_adapter(const choice_input *entries, std::size_t count,
                                 LUID game_luid,
                                 const selection_override *override_request = nullptr);
}
