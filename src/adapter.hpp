// MGPU Bridge - adapter enumeration and selection (T2)
//
// Current contract: the swapchain's device LUID is the render identity.  A
// display-attached GPU may expose a display-alias LUID beside its physical row;
// adapter.cpp resolves the game row with KMTQAITYPE_ADAPTERADDRESS_RENDER so
// the physical render BDF, not the display ownership or alias row, is the
// render identity. The NR candidate must be another verified physical NVIDIA
// adapter. Outputs, display ownership, names, SubSysId, VRAM and enumeration
// order are diagnostics only.
// mgpu.selection.ini is an opt-in launcher request; absent or Override=0 is the
// automatic path, and an enabled request narrows the same eligible set by BDF.
//
// Selection contract:
//   - the game LUID must come from the device that owns the swapchain;
//     init_device is provisional (UE5 probes adapters first);
//   - the render adapter must be non-software with a kernel-verified PCI BDF,
//     directly or through the render-specific address of its display alias;
//   - NR is the only other verified physical NVIDIA adapter;
//   - Unknown is not physical; no unique result means refuse, not guess;
//   - outputs, display ownership, name, SubSysId, VRAM and enumeration order
//     are diagnostics only.
//
// mgpu.selection.ini is the opt-in launcher interface. Absent or Override=0 is
// the automatic path above. An enabled request narrows the same physical/NVIDIA
// set by BDF; a miss or duplicate refuses without falling back. Binding keys on
// this run's LUID, never an enumeration index or a persisted LUID.
#pragma once

#include <windows.h>

// Forward declarations keep ReShade's headers out of this interface;
// only adapter.cpp needs them.
namespace reshade { namespace api { struct device; struct swapchain; } }

namespace mgpu::adapter
{
    struct selection_result
    {
        bool valid = false;               // an adapter was selected
        bool game_luid_known = false;     // known from any source (provisional or swapchain)
        bool game_luid_from_swapchain = false;   // the only source that authorises a selection
        LUID game_luid{};
        LUID selected_luid{};
        UINT selected_index = 0;          // log only - never used for binding
        // Diagnostic output counts retained for existing status lines; they
        // do not participate in selection.
        UINT selected_outputs = 0;
        UINT game_outputs = 0;
        char selected_desc[128]{};
        const char *rule = "none";
        // AddRef'd IDXGIAdapter1 for T3's D3D12CreateDevice; released by
        // shutdown(). nullptr when no adapter was selected.
        void *selected_adapter = nullptr;
    };

    // Game thread (init_device callback). Logs the device's LUID and
    // captures the game LUID as a *provisional* value when none is known
    // yet. The first device event also enumerates the full adapter table
    // (with the VRAM diagnostics), so the table exists in the log even if
    // no swapchain ever arrives. The selection itself is deferred - it
    // may only proceed once a swapchain-derived game LUID exists (see
    // on_swapchain).
    void on_device(::reshade::api::device *device);

    // Game thread (init_swapchain callback). The device that owns the
    // swapchain is the authoritative game render device; its LUID
    // overrides any provisional value and arms the one-shot selection.
    // Subsequent swapchain events (resizes) are logged, never re-select.
    void on_swapchain(::reshade::api::swapchain *swapchain, bool resize);

    // R227 (DX11 producer). A D3D11 game chain cannot establish the game
    // luid the way a D3D12 one does; the D3D11 device's adapter can. Same
    // effect as on_swapchain's D3D12 path: the luid is recorded as
    // swapchain-derived and the one-shot selection runs. Called once, from
    // dx11_producer::init; a later call with the luid already established
    // is logged and ignored, as a second init_swapchain would be.
    void note_game_luid_d3d11(unsigned long long luid_low, long luid_high);

    // Releases the selected adapter reference. Bridge thread, at shutdown.
    void shutdown();

    // Worker thread. ready_event() is valid from before the bridge thread
    // is spawned (created on the game thread first). The event is set
    // only when the selection is *decided* - an adapter selected, or a
    // terminal refusal logged. A deferral (awaiting the swapchain-derived
    // game LUID) is not a decision.
    HANDLE ready_event();
    void   get_selection(selection_result &out);

    // P7.10. Milliseconds since the last init_swapchain event of any kind,
    // resizes included; 0 when none has arrived yet, which reads as "not
    // quiet" and is the safe answer for the caller.
    //
    // AutoArm needs it. The stream is armed once against the game's swapchain
    // as it stands at that instant - source size, format, row pitch and the
    // shared heap are fixed then - so a game that rebuilds its swapchain
    // afterwards leaves the consumer bound to an arrangement that no longer
    // exists. A rig log caught exactly that: a ResizeBuffers on the game's
    // chain, then a continuous run of DROPPED and REORDERED seals a second
    // later. Anything arming by itself waits for this to go quiet.
    unsigned long long ms_since_last_swapchain_event();

    // R174. The same measurement, restricted to swapchain events whose
    // device LUID is the game's. The one above counts the bridge's own
    // present chain as well, which is right for AutoArm and wrong for any
    // caller whose question is "is the GAME mid-teardown". SwapGuard (R170)
    // is that caller. Returns ~0ull - QUIET - when no game swapchain event
    // has been seen; the reason for the opposite default is at the
    // definition.
    unsigned long long ms_since_last_game_swapchain_event();

    // P7.10. How many swapchain events named a device that was not d3d12.
    // Nonzero with no selection means the title is D3D11 or Vulkan rather than
    // a D3D12 title that has not reached its swapchain yet - a distinction the
    // panel cannot make any other way, and without which the only honest thing
    // it could display is "waiting", forever.
    // R184. Swapchain events whose device LUID was the game's, this run.
    unsigned game_swapchain_events();

    // R182. Live budget and this process's usage on the adapter the GAME
    // renders on. False until a game LUID exists. NOT to be called while
    // holding the stream's s.cs - see the definition.
    bool game_adapter_vmem(unsigned long long &budget, unsigned long long &usage);

    unsigned non_d3d12_swapchain_events();

    // T3 instrumentation: log the adapter LUID of any device event in the
    // process (init_device / destroy_device) - including our own T3
    // device, which independently confirms the binding.
    void log_device_luid(const char *event, ::reshade::api::device *device);
}
