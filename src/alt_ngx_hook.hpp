// MGPU Bridge - R377 (0.5.1 discovery): the alternative NGX route - N01950's inline hook, as its own module.
//
// WHAT IT IS. N01950's method (PR "non-native frame generation", ngx_hook.cpp, "PORT B2"): inline hooks
// (SafetyHook) on the NGX contract entries. [NGX-TABLE 2026-12-27] The table covers the app-side
// nvngx_dlss.dll / nvngx_dlssg.dll / nvngx_dlssd.dll and the driver nvngx.dll / _nvngx.dll. For every
// loaded row it hooks D3D11 and D3D12 CreateFeature / EvaluateFeature / ReleaseFeature, plus the
// optional EvaluateFeature_C when the DLL exports it. All loaded rows are hooked, not only the first:
// each detour borrows that slot's own trampoline through calibrator::external_use_originals, so a
// process with several NGX modules forwards to the right real function. [CALIB-PURGE 2026-12-27]
// It is now the ONLY door into the table capture: the old calibrator installer (IAT/data scan)
// is removed. The same table, scene-handle latch, vector copy at evaluate (R106), frame-generation
// map and depth source (R376) remain, always-live, with no Calib key.
//
// KEY. NgxHook=1. Absent or 0: nothing of this file runs beyond one read of mgpu.ini at the one-shot and one
// relaxed load per present. With NgxHook=1 the inline detours are installed; table capture is always live.
// If the hook cannot be installed there is NO fallback installer and the log says so at ERROR.
//
// WHAT IS MINE, NOT N01950'S (each is a rule of this project applied to the method):
//   - the hooks are created disabled, the calibrator is armed with the trampolines, then the hooks are enabled:
//     no call can arrive in a detour before the calibrator knows where the real function is;
//   - a call made by the bridge's own module goes straight to the real function, by return address - not by
//     looking for my parameter names in the block;
//   - SafetyHook is fetched at a pinned version when the build is configured and is never in the repository.
//     A build without it carries a stub: NgxHook=1 is refused in one line and there is NO table-capture
//     fallback (the old installer is deleted).
//
// Lines: [MGPU][R377].
#pragma once

namespace mgpu
{
namespace altngx
{
void init();                   // the one-shot in dllmain: reads NgxHook and makes the first install attempt
bool wanted();                 // NgxHook=1 in a build that carries the inline route
bool pending();                // wanted (one relaxed load): call try_install() once per present
void try_install();            // scans loaded NGX modules at most once per second; late modules are picked up
// [ARM 2026-12-06] make ONE call of ours reach the capture as if the game had made it. Set around the replacement
// point's CreateFeature/EvaluateFeature (fsr2_dlss.cpp), cleared right after; thread-local.
void set_own_as_game(bool on);
void uninstall();              // puts every hooked entry back
}   // namespace altngx
}   // namespace mgpu
