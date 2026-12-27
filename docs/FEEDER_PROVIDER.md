# Feeder synthetic guide provider (DX11 first slice, 2026-12-24)

> **2026-12-27 17:16 (BFB917AF) — unified Feeder lifecycle (supersedes the per-title preset requirement below).**
> The addon now owns the `DLSS5_Feed` technique: `reconcile_technique()` (called on the GAME runtime's
> finish_effects, DX11 and DX12) switches it ON only when `Feeder=1`, the bridge is arming or armed, and
> no native owner/contract is present; it switches it OFF when a native owner wins, while the bridge is
> OFF/unarmed/draining/finished, or when `Feeder=0`. Only one feed preset is needed: it lists
> `DLSS5_Feed` so ReShade loads the shader; whether it runs is decided by the addon. This also stops the
> 84-pass optical flow from running in menus/OFF on Feeder titles. The rule that the BRIDGE runtime must
> not run game effects still holds (`gpu1.ini` stays empty; the addon only toggles the GAME runtime).

Status: tested in the user's Sekiro run on 2026-12-24; an experimental
`SRC_FEEDER=8` provider, not a release. Default OFF. No NGX, DLAA, neural
consumer, or backbuffer write is involved in this slice.

## What it does

For a 64-bit DX11 game with no native upscaler contract, the upstream
DLSS5-Feeder guide shader (`DLSS5_Feed.fx`, MIT; pinned in
`50_author_study/DLSS5-Feeder_52d41bc` at `52d41bc…`) can build motion vectors
and raw depth from the finished frame:

* `DLSS5_MV` — RG16F, pixels, `prev_uv = uv + mv` (Feeder's built-in estimator,
  `DLSS5_MV_PROVIDER=5`, default Refine pipeline);
* `DLSS5_Depth` — R32F raw hardware depth via ReShade generic depth.

This branch adds a new `SRC_FEEDER = 8` provider. `feeder_provider.cpp`
resolves those two ReShade effect textures at the game's DX11
`reshade_finish_effects`, validates their description, and hands the native
textures to `dx11_producer`. The producer copies them into its existing shared
NT-handle carriers on the game adapter. On its D3D12 list it then:

1. publishes one `calibrator::table` row per frame (`src=8`, `evidence=1`,
   `owner_instance=provider generation`) declaring the same-frame D3D12
   colour carrier (`KEY_COLOR`, the table's `color`) together with the depth
   and MV carriers;
2. calls `depthsrc::on_declared_external` with the D3D12 depth carrier;
3. calls the existing `stream_mvec_copy` with the D3D12 vector carrier;
4. passes that same-frame colour/depth/MV carrier triple to the existing
   `stream_on_finish_effects` → Seal v4 → GuideRecord → NR/XeFG path.

No new queue, fence, transport or consumer logic is added. The owner/epoch,
the one slot/submission that carries colour + depth + MV,
`Pipe=2`, `R63`/`R78`/`R825`, and manual End behaviour stay as in clean-060.

## Configuration (proposed; not written by this branch)

```ini
Feeder=1            ; opt-in for SRC_FEEDER; absent/0 means the module is inert
DepthContract=1     ; required strict declared-depth route
DX11=1              ; existing DX11 producer
Depth=1
MVec=3
ArmMode=manual
```

`Feeder=1` without the strict declared-depth route logs a warning and leaves
the producer on its old route. `Feeder=1` with `DepthContract=1` activates the
synthetic provider; the old tap/census vector path and `publish_tap_contract()`
are skipped for this session (one role, one writer). It does not fall back to
the tap if the guide shader is missing or the depth gate fails: the frame
simply ships without guides and the strict arm waits.

The existing `mgpu_depth_tap.fx` is not required for this path; the declared
depth carrier is the producer's R32F mirror of `DLSS5_Depth`.

## ReShade / game setup checklist

1. Copy `assets/reshade-shaders/Shaders/DLSS5_Feed.fx` (and its license notice)
   to the game's ReShade shader folder.
2. Enable the `DLSS5_Feed` technique. Compile it with
   `DLSS5_MV_PROVIDER=5` and the default `MV_PIPELINE=0` (Refine),
   `DEPTH_USE=0` (automatic depth validation). Do not enable
   `DLSS5_Feed_Restore` or `DLSS5_Feed_Debug` for this first slice.
3. Do **not** install/run `dlss5-feed.addon64`, a DLSS5 neural consumer, or a
   second ReShade add-on that writes the same MVs. This branch's only consumer
   is the existing MGPU Bridge NR/XeFG.
4. Start the game, then use the existing manual End to arm. Logs to check:

```
[MGPU][FEEDER] Feeder=1 + strict declared-depth route: synthetic guide provider ON ...
[MGPU][FEEDER] guides READY n=1: DLSS5_MV=0x... RG16F WxH | DLSS5_Depth=0x... R32F WxH | ...
[MGPU][FEEDER] carrier generation 1: depth12=0x... mvec12=0x... WxH ...
[MGPU][FEEDER] PUBLISHED src=8 evidence=1 gen=1 commit=... | ...
[MGPU][OWNER] BOUND ... owner=feeder ...
[MGPU][OWNER] FRAME ... route=contract state=bound owner=feeder ... fresh=yes ... complete=yes ... pair=both
[MGPU][R63] DEPTH TRANSPORT ... mode=1 ... invalid=0 ... contract mismatches=0 ...
[MGPU][R78] MVEC TRANSPORT ... copies=... missing=0 ... contract mismatches=0
[MGPU][GUIDE][NR] ... raw_depth=... raw_mvec=... handle_disagree=0
```

## Known limits of this first slice

* Only the DX11 producer path is wired. D3D12 native-device path and the
  D3D12/DLAA backend are later stages.
* The gate still checks only that the two ReShade textures exist, are
  R32F/RG16F at backbuffer extent, single-sampled, and that
  `DLSS5_MV_PROVIDER=5`. It does **not yet** read the shader's 1×1
  `DLSS5_DepthOK` state, check that the `DLSS5_Feed` technique is enabled, or
  do a GPU content probe. A wrong-content generic-depth buffer or a disabled
  technique can therefore still pass the descriptor gate. This remains a hard
  open gate, not a passed check.
* No camera, no scene-cut reset, no HUD restore, no DLAA, no Feeder mask bias.
  `mv_low_res=1`, `mv_scale=1.0`, jitter 0, raw depth orientation from
  ReShade's `RESHADE_DEPTH_INPUT_IS_REVERSED` (per-effect then global).
* `owner_instance` is the provider/carrier generation. A D3D12 carrier
  recreation, or a changed validated D3D11 guide-texture pair (ReShade
  reload/provider rebuild), changes it and intentionally produces `EPOCH LOST`,
  requiring manual End OFF→ON — never a silent mid-epoch switch.
* [END-UNIFY 2026-12-27] Native priority is scoped to **one explicit End arm**,
  not the whole process. Within the arm Feeder refuses once a native guide
  owner/contract (src 1..5) is bound or has been seen as the rejected contender
  (including a lost Feeder-first epoch). The old R236 Init hint lived on the
  removed Calib GPa handler and no longer feeds this gate; the inline hook's
  actual published table and the one-frame settle provide native priority.
  An explicit End ON calls `reset_contract_epoch()`, which
  clears the rejected-contender veto and advances `reset_serial`; Feeder's
  next `active()` consumes it on the game thread, re-reads `Feeder=1` from the
  file, and marks its first new-epoch table `reset=1`. It holds back its first
  preparation so an active native publisher gets one evaluate/finish-effects
  frame. TAA can then fall back to Feeder; switching back to DLSS and pressing
  End makes native bind first again. There is still no automatic mid-epoch
  yield/preemption: a native table arriving while Feeder is bound loses that
  epoch and needs the next explicit End ON.
* Feeder's D3D12 carriers must be directly shareable RG16F. If that share is
  unavailable the vector half is absent for the session; the game-vector
  conversion carrier is not used for synthetic guides.
* The table declares the same-frame colour (`KEY_COLOR`), depth and MV carriers;
  NR consumes the raw half of the per-frame `xfg_guide_record`, and XeFG reads
  the same record's finalized half populated from seal v4. The optional NR
  jitter/mvscale/reset inputs remain on the existing always-live table-capture path; they
  are **not** moved into the per-frame record by this slice, so optional-field
  unification is still open. Passing `mv_scale`/`depth_inverted` directly into
  NR from a live table was tried and reverted as an out-of-record consumer
  override.
* The contract-only source/effective-value diagnostics are enabled for Feeder
  without requiring an unrelated NGX/FFX/FSR2 hook switch. `R825` Feeder-reset
  delivery is not claimed: the one-frame reset is overwritten before NR's
  first consumption in the observed run.
* Live-tested normal path: Sekiro 3840×2160, 2026-12-24 22:01–22:04, build
  `D3EA3C43…` with `OWNER FRAME fields=color:feeder,depth:feeder,mvec:feeder`
  on 48 frames, `R63`/`R78` 0 contract mismatches, `[GUIDE][NR]` 5401/5401 raw
  entries and `handle_disagree=0`, `XFG GUIDE owner=8 epoch=3 pair=1`.
  Cleanup build `4EADCE69…` (extra live-table NR overrides reverted; 2,262,528 B)
  was live-run 22:11–22:13: 21/21 owner frames had `color:feeder`, `R63`/`R78`
  0 contract mismatches, `[GUIDE][NR]` 2401/2401 raw entries and `handle_disagree=0`,
  `XFG GUIDE owner=8 epoch=3 pair=1`, `R105`/`R105b` absent as expected, 0 actual
  `EPOCH LOST`, 0 `| ERROR |`. XeFG slot-reuse guard: n=2401, min=min_clean=2,
  `1: 0`, tags=2401 fails=0; `skipped_fplus1_prefetch=2401 pipe=2`.

## Attribution

`assets/reshade-shaders/Shaders/DLSS5_Feed.fx` is copied unmodified from
DLSS5-Feeder commit `52d41bc8730e7882f0f25cd4deea97f29869c68d`, MIT,
Copyright (c) 2026 Jean-Laurent ROUZIES; see the accompanying
`DLSS5-Feeder-LICENSE.txt`. Nothing from Feeder's `external/`, host, UI,
other graphics APIs or neural consumers is included.

## 2026-12-24 live-test notes (Sekiro, windowed)

- Use **windowed / borderless windowed**, never exclusive fullscreen
  (`DcompOverlay=0` own-window mode cannot show over an exclusive-fullscreen
  game). `[R241] ... EXCLUSIVE FULLSCREEN ... will not be visible here` is the
  warning. A topmost/strip-game-window experiment was removed: the real cause
  was fullscreen, and windowed gameplay works with `DispFollow=1` alone.
- `Feeder=1` guide source verified live: `[OWNER] ... owner=feeder`,
  `table_src=feeder`, `fields=... depth:feeder, mvec:feeder`; no `[RTA]`/TAA/
  `[REP]`/`src=5` lines. Depth is real: `[R63]` 100% valid,
  `[R244] REVERSED-Z agrees`.
- On DX11, the game's ReShade runtime is D3D11 while the bridge runtime is
  D3D12. `dllmain.cpp` now maps the D3D11 runtime to `g_rt_game` so the R158
  overlay mirror opens Home's overlay on the bridge runtime too (previously
  `[MP3] ... on the neither runtime`, no `[R160]`, panel only after F6).
- [END-UNIFY 2026-12-27] `present_resize` is still the only ResizeBuffers and
  the only place a first-arm XeFG handover arms. The source now also carries
  `xfg_try_late_handover`: if XeFG was 0 at startup and the chain is already an
  HWND chain at the source size/format with enough buffers, a later End ON with
  XeFG=1 may let Intel consume the chain without a second resize. The gate
  still cannot repair a composition chain, a format-gated FP16 chain, a chain
  that is too shallow, or an init-time provider setting baked into a live
  context; those still need a process restart. This late path was compiled and
  reviewed but **not independently exercised end-to-end** before this note
  (the operator waived a cold XeFG=0 run). A live proxy cannot be removed
  without process exit; turning XeFG/XeFGGen off keeps it in passthrough.

## 2026-12-27 quality-next slice: read-only observation (default OFF)

`FeederObserve=1` enables two private D3D11 staging textures for the existing
1x1 RGBA16F `DLSS5_Global` and `DLSS5_DepthOK` shader outputs. Every 30th
prepared frame the add-on copies those two texels and reads them on a later
frame with `Map(DO_NOT_WAIT)`. It adds no full-screen readback, no blocking
`GetData`, no flush, no extra queue/fence, and does not write the guide,
table, reset, owner/epoch, Seal/GuideRecord or consumer paths. The default
(key absent/0) is one cached atomic check per prepared frame.

Log lines: `[MGPU][FEEDER][OBS] sampled=<prepared frame> age=<frames> | Global
x=... y=... z=... w=... | DepthOK good=... consistency=... range=...
samples=... | global_ok=... depth_ok=... usable=... reason=... | issued=...
read=... ok=... busy=... fault=...`. `age` is in prepared frames. `usable`
only repeats the shader's `good>=30` threshold; it is not a gate. Start the
live collection with `FeederObserve=1` and the usual Feeder configuration.

`FeederObserveFault=1` is a test-only fault injection: it changes only the
decoded observation copy to `DepthOK.good=999`, producing a named WARN
`reason=depthok_range fault=1`. It never reaches a guide or a consumer.

The offline quality sweep is in
`40_reports/ANALYSIS_20261227_0355_FEEDER_GUIDE_QUALITY_PHASE1_ZH.md`.
`CAMERA_MODEL=1` is an upstream, default-OFF uniform that showed large oracle
vector gains on steady fxlab pan/strafe, unchanged HUD/dolly means, and early
f100 regressions under noise/mesh/fx fixtures. It is **not a default and not
live-verified for final NR/XeFG**; only use it as an opt-in A/B candidate
and remove it to roll back. The shader is unchanged.

## 2026-12-27 stability slice: technique guard and health-transition alerts

`prepare_d3d11` now asks ReShade for the `DLSS5_Feed` technique in
`DLSS5_Feed.fx` and requires it to exist and be enabled before accepting the
bound MV/Depth textures. A missing/recompiling/disabled technique can leave
last frame's textures bound; the gate refuses the whole pair with
`guide gate: ... DLSS5_Feed technique missing or disabled; ...` instead of
  publishing stale guides. This is a CPU-side state check, not proof that the
  GPU executed the pass; the old readback content probes are removed.
Existing provider=5, descriptor/extent, same-frame pair, owner/epoch and
generation/reset rules are unchanged.

With `FeederObserve=1`, the raw one-line sample schema is unchanged. A pure
state machine additionally logs `WARN [MGPU][FEEDER][OBS] DepthOK health
dropped: usable=0 ...` only on a usable-to-unusable transition after a usable
sample (startup warm-up is not a drop), and `INFO ... recovered ... after N
unusable samples` on the reverse transition. It is observation only: no reset
or gate is applied. BO3 OBS1 (camera off) and CAMERA1 (camera on, user:
"感觉差不多，可以留着") were both observation-clean (322/322 and 487/487
samples). The BO3 deployment keeps `FeederObserve=1` and `CAMERA_MODEL=1`;
the new guard build awaits its first real BO3 run for the technique gate.

## 2026-12-27 DX12 backend (same SRC_FEEDER=8 provider)

The Feeder identity is API-neutral: DX12 is **not** a second provider or a
second vector/depth producer. `feeder_provider.cpp::prepare_d3d12` adds a
native D3D12 acquisition path under the same `SRC_FEEDER=8`/evidence=1 owner,
the same `calibrator::table`, owner/epoch ledger, Seal v4 and GuideRecord.
There is no D3D11 producer/carrier copy on a D3D12 title: ReShade's Feeder
textures already live on the game's D3D12 device. The function validates the
effect provider/technique and native `DLSS5_MV` RG16F / `DLSS5_Depth` R32F
descriptors, publishes the table with the backbuffer as colour, then records
the existing `depthsrc::on_declared_external` and
`stream_mvec_copy_declared` copies on ReShade's own finish-effects list
(effect outputs are in ALL_SHADER_RESOURCE 0xC0; the helpers restore it).
The D3D12 finish path substitutes these handles for the probe's depth/MV
handles before `stream_on_finish_effects`; a fresh pair is still required
every frame, and a changed effect texture handle bumps the owner generation.
Native-owner veto and whole-pair withholding are unchanged.

DX11 titles do not execute this path. `FeederObserve` remains D3D11-only;
there is no separate D3D12 content readback; `Feeder=1` on
DX12 is intended for a no-native-guide test first: disable NGX/FFX hooks and
the A3 RE Scene table feed (the latter is suppressed by `TaaBackendBridge=1`,
or by removing its external provider), otherwise the existing native-owner
veto refuses Feeder. RE4 is the first pilot (`ACA6DDFD...E1F97`,
2,178,048 B, ctest 9/9); its real-game run was still pending at the time of
this note, so this backend is compiled/static-reviewed, not yet live-proven.

### Deployment requirement: keep the Feeder preset off the bridge ReShade runtime

A bridged process has two ReShade runtimes: the game (`ReShade.ini`) and the
bridge window (`ReShade2.ini`). If `ReShade2.ini` points at the game preset,
`DLSS5_Feed` is executed a second time on the bridge runtime's GPU-1 swapchain
after it is resized to the full 3840x2160 output — all 80 Feeder passes on the
neural output, producing guide textures nothing consumes. This is a deployment
error, not a shader setting: the RE4 first run showed both `[P1.6]` runtimes
enabling Feeder, and the bridge runtime competing with NR/XeFG. Keep the bridge
runtime on an empty preset (`gpu1.ini` with `Techniques=` empty) by setting
`ReShade2.ini` `PresetPath=.\gpu1.ini`; FF7 Rebirth already had this layout.
RE4 and CP2077 pilots were fixed this way on 2026-12-27 after the RE4 perf1
investigation (`40_reports/ANALYSIS_20261227_0510_RE4_DX12_FEEDER_PERF1_ZH.md`).

### Root guard (2026-12-27): code no longer relies on per-game preset edits

The per-game `gpu1.ini` change alone is not a root fix: a new deployment can
forget it.  `dllmain.cpp::guard_bridge_runtime_no_effects` now runs on every
D3D12 runtime classified as BRIDGE (not the game LUID).  If it finds any
enabled technique it switches ALL effects OFF on that bridge runtime alone
with `effect_runtime::set_effects_state(false)` and logs `[MGPU][P1.6g]`.
It never touches the GAME runtime, never edits a preset and never calls
`set_technique_state` (so a shared preset cannot be auto-saved disabled).
Empty bridge presets stay the preferred `ReShade2.ini PresetPath=.\gpu1.ini`
fix because they also avoid compiling the 80-pass Feeder on GPU 1.

If ReShade's `Effect Runtime Sync` is ON (`R334`), disabling effects on one
runtime would mirror to the other and disable Feeder on the game too; the
guard records that verdict (`g_rt_sync_on`) and skips the auto-off in that
mode.  The current machines read sync=off.  The root guard is compiled in
build `1FE0569780E4DC224955A9F77D8968F254A8C6555040578B75213E316D18F2AB`
(2,179,072 B, 2026-12-27 05:20:32) and deployed to RE4/FF7/CP2077; it has
not yet been live-exercised on a deliberately shared bridge preset.

### Scope (2026-12-27): Feeder is the fallback for games with no native upscaling

Feeder is **not** the default for every DX12 title.  Guide inputs follow the
game's contract: games with native upscaling use the existing NGX/FFX inline
hooks; RE Engine uses the RE Framework provider; FSR2 uses its hook; **only
DX11/DX12 games with no native upscaling use Feeder** as the universal guide
fallback (worse guide quality than native, but no guessing).  The RE4/FF7/CP2077
Feeder-only configurations used in the 2026-12-27 tests were simulations of the
no-native-upscale case; RE4 and FF7 have dedicated providers in production.

The old D3D12 guessing layer was removed in
build `A5A2F60A...F468` (2026-12-27 05:47, first pass).  Declared-source delivery
used by native providers remains: `set_mvec_override`/`mvec_source`, R315
`MVecBarrierSource=1/2` barrier/tail, `MvecFromEval`, Jitter/SFPath and
declared depth.  The old probe's candidate table/ranking was never a native
contract; R315 only matches the published/declared handle.
