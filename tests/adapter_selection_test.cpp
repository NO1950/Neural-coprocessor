#include "adapter_selection.hpp"

#include <cstdio>
#include <cstdlib>

namespace
{
    using mgpu::adapter::choice_input;
    using mgpu::adapter::choice_result;
    using mgpu::adapter::decision;
    using mgpu::adapter::pci_address;
    using mgpu::adapter::pci_proof;
    using mgpu::adapter::refusal;
    using mgpu::adapter::selection_override;

    unsigned g_checks = 0;

    LUID luid(LONG high, DWORD low)
    {
        LUID out{};
        out.HighPart = high;
        out.LowPart = low;
        return out;
    }

    pci_address bus(unsigned b, unsigned d, unsigned f)
    {
        pci_address out;
        out.bus = b;
        out.device = d;
        out.function = f;
        return out;
    }

    choice_input card(DWORD id, bool software, bool nvidia, pci_proof proof, pci_address address)
    {
        choice_input out{};
        out.luid = luid(0, id);
        out.software = software;
        out.neural_capable = nvidia;
        out.proof = proof;
        out.address = address;
        return out;
    }

    choice_input physical_nv(DWORD id, unsigned b)
    {
        return card(id, false, true, pci_proof::verified, bus(b, 0, 0));
    }

    void require(bool condition, const char *name, const char *what)
    {
        ++g_checks;
        if (!condition)
        {
            std::fprintf(stderr, "adapter selection regression [%s]: %s\n", name, what);
            std::exit(1);
        }
    }

    void expect(const char *name, const choice_input *entries, std::size_t count,
                LUID game, const selection_override *request,
                bool valid, std::size_t selected, decision by, refusal why)
    {
        const choice_result r = mgpu::adapter::choose_adapter(entries, count, game, request);
        require(r.valid == valid, name, "valid");
        require(r.selected_index == selected, name, "selected index");
        require(r.by == by, name, "deciding mode");
        require(r.why == why, name, "refusal reason");
    }
}

int main()
{
    const LUID game = luid(0, 0x1000E);
    {
        const choice_input t[] = {physical_nv(0x14667, 2), physical_nv(0x1000E, 1)};
        const choice_result r = mgpu::adapter::choose_adapter(t, 2, game);
        require(r.valid && r.by == decision::automatic && r.selected_index == 0,
                "two physical NVIDIA", "automatic picks the other physical NVIDIA");
        require(r.game_luid_found && r.render_physical && r.nr_candidates == 1 && r.nr_matches == 0,
                "two physical NVIDIA", "render proof and counters");
    }
    {
        const choice_input t[] = {physical_nv(0x1000E, 1), physical_nv(0x14667, 2)};
        expect("enumeration reorder", t, 2, game, nullptr, true, 1, decision::automatic, refusal::none);
    }
    {
        const choice_input t[] = {
            physical_nv(0x1000E, 1),
            physical_nv(0x14667, 2),
            card(0x4E85F, false, true, pci_proof::absent, {}),       // virtual display clone
            card(0x14EF9, true, false, pci_proof::absent, {}),      // WARP
        };
        const choice_result r = mgpu::adapter::choose_adapter(t, 4, game);
        require(r.valid && r.selected_index == 1 && r.nr_candidates == 1,
                "virtual clone and WARP excluded", "only verified physical NVIDIA is counted");
    }
    {
        const choice_input t[] = {
            card(0x20001, false, true, pci_proof::verified, bus(1, 0, 0)),
            card(0x20002, false, true, pci_proof::unknown, {}),
        };
        expect("unknown proof excluded", t, 2, luid(0, 0x20001), nullptr, false,
               static_cast<std::size_t>(-1), decision::none, refusal::nr_missing);
    }
    {
        const choice_input t[] = {
            card(0x20001, false, true, pci_proof::verified, bus(1, 0, 0)),
            card(0x20002, false, true, pci_proof::absent, {}),
        };
        const choice_result r = mgpu::adapter::choose_adapter(t, 2, luid(0, 0x20001));
        require(!r.valid && r.why == refusal::nr_missing && r.nr_candidates == 0,
                "single virtual clone", "the old single-candidate shortcut must not bypass physical proof");
    }
    {
        const choice_input t[] = {
            card(0x30001, true, true, pci_proof::unknown, {}),
            physical_nv(0x30002, 2),
        };
        const choice_result r = mgpu::adapter::choose_adapter(t, 2, luid(0, 0x30001));
        require(!r.valid && !r.render_physical && r.why == refusal::render_not_physical,
                "software render host", "a software game adapter cannot authorise an NR card");
    }
    {
        const choice_input t[] = {
            card(0x30011, false, true, pci_proof::absent, {}),
            physical_nv(0x30012, 2),
        };
        expect("virtual render host", t, 2, luid(0, 0x30011), nullptr, false,
               static_cast<std::size_t>(-1), decision::none, refusal::render_not_physical);
    }
    {
        const choice_input t[] = {
            card(0x30021, false, true, pci_proof::unknown, {}),
            physical_nv(0x30022, 2),
        };
        expect("unknown render proof", t, 2, luid(0, 0x30021), nullptr, false,
               static_cast<std::size_t>(-1), decision::none, refusal::render_not_physical);
    }
    {
        const choice_input t[] = {physical_nv(0x40001, 1)};
        expect("single GPU machine", t, 1, luid(0, 0x40001), nullptr, false,
               static_cast<std::size_t>(-1), decision::none, refusal::nr_missing);
    }
    {
        const choice_input t[] = {
            physical_nv(0x40011, 1),
            physical_nv(0x40012, 2),
            physical_nv(0x40013, 3),
        };
        const choice_result r = mgpu::adapter::choose_adapter(t, 3, luid(0, 0x40011));
        require(!r.valid && r.why == refusal::nr_ambiguous && r.nr_candidates == 2,
                "three discrete GPUs automatic", "automatic refuses two NR candidates instead of guessing");
    }
    {
        const choice_input t[] = {
            physical_nv(0x50001, 1),
            physical_nv(0x50002, 2),
            card(0x50003, false, false, pci_proof::verified, bus(3, 0, 0)),   // real iGPU
            card(0x50004, false, true, pci_proof::absent, {}),                // clone
        };
        const choice_result r = mgpu::adapter::choose_adapter(t, 4, luid(0, 0x50001));
        require(r.valid && r.selected_index == 1 && r.nr_candidates == 1,
                "real iGPU and clone ignored", "a non-NVIDIA physical card is not an NR candidate");
    }
    {
        const choice_input t[] = {
            card(0x50011, false, false, pci_proof::verified, bus(1, 2, 0)),  // real iGPU renders
            physical_nv(0x50012, 2),
        };
        const choice_result r = mgpu::adapter::choose_adapter(t, 2, luid(0, 0x50011));
        require(r.valid && r.selected_index == 1 && r.render_physical,
                "physical non-NVIDIA renderer", "render role is physical, not NVIDIA-gated");
    }
    {
        const choice_input t[] = {
            physical_nv(0x50021, 1),
            card(0x50022, false, false, pci_proof::verified, bus(2, 0, 0)),
        };
        expect("iGPU is not an NR fallback", t, 2, luid(0, 0x50021), nullptr, false,
               static_cast<std::size_t>(-1), decision::none, refusal::nr_missing);
    }
    {
        const choice_input t[] = {
            physical_nv(0x60001, 1),
            card(0x60002, false, true, pci_proof::verified, bus(1, 0, 0)),   // same physical card
            physical_nv(0x60003, 2),
        };
        const choice_result r = mgpu::adapter::choose_adapter(t, 3, luid(0, 0x60001));
        require(r.valid && r.selected_index == 2 && r.nr_candidates == 1,
                "same BDF as render", "a second table row for the render card is not another physical GPU");
    }
    {
        // A display-attached GPU's game LUID can be its alias row. adapter.cpp
        // resolves that row to the physical render BDF (2:0:0) before policy;
        // the physical row for the same BDF is the render card, not a second
        // NR candidate. The other physical GPU (1:0:0) is the only choice.
        const choice_input t[] = {
            card(0x60021, false, true, pci_proof::verified, bus(2, 0, 0)),  // resolved alias
            physical_nv(0x60022, 2),                                        // same physical GPU
            physical_nv(0x60023, 1),                                        // other physical GPU
        };
        const choice_result r = mgpu::adapter::choose_adapter(t, 3, luid(0, 0x60021));
        require(r.valid && r.selected_index == 2 && r.nr_candidates == 1,
                "display-alias render on display GPU", "other physical GPU is selected, same-BDF row excluded");
    }
    {
        // Same rule with a physical non-NVIDIA renderer (A main, N secondary).
        const choice_input t[] = {
            card(0x60031, false, false, pci_proof::verified, bus(2, 0, 0)),
            card(0x60032, false, false, pci_proof::verified, bus(2, 0, 0)),
            physical_nv(0x60033, 1),
        };
        const choice_result r = mgpu::adapter::choose_adapter(t, 3, luid(0, 0x60031));
        require(r.valid && r.selected_index == 2 && r.nr_candidates == 1,
                "non-NVIDIA display-alias render", "AMD/Intel render card is accepted; physical NVIDIA is the other card");
    }
    {
        const choice_input t[] = {
            physical_nv(0x60011, 1),
            card(0x60012, false, true, pci_proof::verified, bus(2, 0, 0)),
            card(0x60013, false, true, pci_proof::verified, bus(2, 0, 0)),
        };
        const choice_result r = mgpu::adapter::choose_adapter(t, 3, luid(0, 0x60011));
        require(!r.valid && r.why == refusal::nr_ambiguous && r.nr_candidates == 2,
                "duplicate candidate BDF", "two eligible table entries with one address are ambiguous");
    }
    {
        const choice_input t[] = {physical_nv(0x70001, 1), physical_nv(0x70001, 2)};
        expect("duplicate game LUID", t, 2, luid(0, 0x70001), nullptr, false,
               static_cast<std::size_t>(-1), decision::none, refusal::game_luid_not_unique);
    }
    {
        const choice_input t[] = {physical_nv(0x70011, 1)};
        expect("missing game LUID", t, 1, luid(0, 0xDEAD), nullptr, false,
               static_cast<std::size_t>(-1), decision::none, refusal::game_luid_missing);
        expect("null entries", nullptr, 1, luid(0, 0x70011), nullptr, false,
               static_cast<std::size_t>(-1), decision::none, refusal::bad_input);
    }
    {
        const choice_input t[] = {physical_nv(0x71001, 1), physical_nv(0x71002, 2)};
        selection_override off;
        off.enabled = false;
        off.has_nr = true;
        off.nr = bus(9, 9, 9);
        expect("disabled override ignored", t, 2, luid(0, 0x71001), &off, true, 1,
               decision::automatic, refusal::none);
    }
    {
        const choice_input t[] = {physical_nv(0x72001, 1), physical_nv(0x72002, 2)};
        selection_override bad;
        bad.enabled = true;
        expect("enabled override missing NR", t, 2, luid(0, 0x72001), &bad, false,
               static_cast<std::size_t>(-1), decision::none, refusal::request_missing_nr);
    }
    {
        const choice_input t[] = {physical_nv(0x73001, 1), physical_nv(0x73002, 2)};
        selection_override request;
        request.enabled = true;
        request.has_nr = true;
        request.nr = bus(9, 0, 0);
        expect("manual miss does not fall back", t, 2, luid(0, 0x73001), &request, false,
               static_cast<std::size_t>(-1), decision::none, refusal::nr_request_missing);
    }
    {
        const choice_input t[] = {physical_nv(0x74001, 1), physical_nv(0x74002, 2)};
        selection_override request;
        request.enabled = true;
        request.has_nr = true;
        request.nr = bus(2, 0, 0);
        request.has_render = true;
        request.render = bus(3, 0, 0);
        expect("manual render mismatch", t, 2, luid(0, 0x74001), &request, false,
               static_cast<std::size_t>(-1), decision::none, refusal::render_mismatch);
        request.render = bus(1, 0, 0);
        expect("manual render match", t, 2, luid(0, 0x74001), &request, true, 1,
               decision::manual, refusal::none);
    }
    {
        const choice_input t[] = {
            physical_nv(0x75001, 1),
            physical_nv(0x75002, 2),
            physical_nv(0x75003, 3),
            card(0x75004, false, true, pci_proof::absent, {}),
        };
        selection_override request;
        request.enabled = true;
        request.has_nr = true;
        request.nr = bus(3, 0, 0);
        const choice_result r = mgpu::adapter::choose_adapter(t, 4, luid(0, 0x75001), &request);
        require(r.valid && r.by == decision::manual && r.manual && r.selected_index == 2,
                "three GPUs manual choice", "requested verified physical NVIDIA is selected");
        require(r.nr_candidates == 2 && r.nr_matches == 1,
                "three GPUs manual counters", "two eligible candidates, one requested match");
    }
    {
        const choice_input t[] = {physical_nv(0x76001, 1), physical_nv(0x76002, 2)};
        selection_override request;
        request.enabled = true;
        request.has_nr = true;
        request.nr = bus(1, 0, 0);   // the render card itself
        expect("manual picks render card", t, 2, luid(0, 0x76001), &request, false,
               static_cast<std::size_t>(-1), decision::none, refusal::nr_request_missing);
    }
    {
        const choice_input t[] = {
            physical_nv(0x77001, 1),
            physical_nv(0x77002, 2),
            card(0x77003, false, true, pci_proof::absent, bus(4, 0, 0)),
            card(0x77004, false, false, pci_proof::verified, bus(3, 0, 0)),
        };
        selection_override request;
        request.enabled = true;
        request.has_nr = true;
        request.nr = bus(3, 0, 0);   // real but non-NVIDIA
        expect("manual picks non-NVIDIA", t, 4, luid(0, 0x77001), &request, false,
               static_cast<std::size_t>(-1), decision::none, refusal::nr_request_missing);
        request.nr = bus(4, 0, 0);   // NVIDIA identity but no verified bus
        expect("manual picks clone", t, 4, luid(0, 0x77001), &request, false,
               static_cast<std::size_t>(-1), decision::none, refusal::nr_request_missing);
    }
    {
        const choice_input t[] = {
            physical_nv(0x78001, 1),
            card(0x78002, false, true, pci_proof::verified, bus(2, 0, 0)),
            card(0x78003, false, true, pci_proof::verified, bus(2, 0, 0)),
        };
        selection_override request;
        request.enabled = true;
        request.has_nr = true;
        request.nr = bus(2, 0, 0);
        expect("manual duplicate BDF", t, 3, luid(0, 0x78001), &request, false,
               static_cast<std::size_t>(-1), decision::none, refusal::nr_request_ambiguous);
    }
    {
        const choice_input t[] = {
            card(0x79001, true, true, pci_proof::unknown, {}),
            physical_nv(0x79002, 2),
        };
        selection_override request;
        request.enabled = true;
        request.has_nr = true;
        request.nr = bus(2, 0, 0);
        expect("manual cannot waive render proof", t, 2, luid(0, 0x79001), &request, false,
               static_cast<std::size_t>(-1), decision::none, refusal::render_not_physical);
    }

    if (std::getenv("MGPU_ADAPTER_TEST_FAULT") != nullptr)
        require(false, "fault injection", "MGPU_ADAPTER_TEST_FAULT was set");

    std::printf("adapter_selection_test: PASS (%u checks)\n", g_checks);
    return 0;
}
