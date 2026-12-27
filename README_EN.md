# Neural Coprocessor / MGPU Bridge (2026-12-27: Feeder fallback · one universal INI · big cleanup)

**Run DLSS Neural Rendering on a second GPU while the first GPU renders the game.**

> **Simplest rule for players:** **wait until you see the actual game picture, then press End.** Games with native upscaling use it automatically; older games with no native upscaling (BO3, Sekiro) use the **Feeder fallback**. Do not press End in the title/loading/menu screens.

**English** | **[简体中文](README.md)**

![release](https://img.shields.io/badge/release-feeder--dx11--20261227-orange)
![platform](https://img.shields.io/badge/platform-Windows%20x64-blue)
![license](https://img.shields.io/badge/license-MIT-green)

**[Download](https://github.com/NO1950/Neural-coprocessor/releases/latest)** · **[简体中文](README.md)** · **[2026-12-27 update (plain language, ZH)](docs/UPDATE_20261227_ZH.md)** · **[English update](docs/UPDATE_20261227_EN.md)** · **[HDR note](#hdr-support-matrix)** · **[Issues](https://github.com/NO1950/Neural-coprocessor/issues)**

This is a maintenance fork of `maohgad-web/Neural-coprocessor` 0.6.0 (default branch `pr/060-xess-fg`). **Current version (2026-12-27 final, build BFB917AF)** continues clean-060: on top of the 12-24 contract owner / same-frame GuideRecord / manual End design it adds the **Feeder fallback provider** (games with no native upscaling), a **unified Feeder lifecycle** (the addon switches the optical-flow shader on/off; one feed preset), **declared-depth ARM**, the **FSR2 gate**, **one universal INI**, and deletes the old Calib / census / tap-learning / probe machinery. Original author Marcelo Guibout; maintained by NO1950; MIT.

> **Download / releases:** <https://github.com/NO1950/Neural-coprocessor/releases>
>
> **Latest build:** **`BFB917AF…` / 2,001,408 B / 2026-12-27 17:16:13**
>
> Packages: `MGPU_Bridge_pack_20261227_full.zip` (full, runtimes included) / `MGPU_Bridge_pack_20261227_lite.zip` (lite, no large third-party runtimes). **There is now only one feed preset** (`ReShadePreset.feed.ini`; already the default in the pack — no empty / DepthTap selection). SHA-256 on the release page and in each pack's `SHA256SUMS.txt`.

---

## 2026-12-27 · Start here (player summary)

**In one sentence:** old games without native upscaling now work; **one universal INI + one feed preset**; Feeder's optical-flow shader is switched on/off by the addon from the owner/arm state (native titles, menus and OFF no longer run it for nothing); a large set of old crash-prone machinery is gone. Full plain-language notes: **[docs/UPDATE_20261227_EN.md](docs/UPDATE_20261227_EN.md)** (Chinese: [UPDATE_20261227_ZH.md](docs/UPDATE_20261227_ZH.md)).

### The five important changes

1. **Feeder fallback (new):** games without native DLSS/FSR (BO3 and Sekiro tested) now work. Feeder uses `DLSS5_Feed.fx` to estimate vectors/depth from the picture; it yields when native upscaling is present. **Feeder is one lifecycle:** the addon switches the shader automatically — OFF when a native owner appears / bridge OFF or unarmed / Feeder=0; ON only when `Feeder=1`, the bridge is arming or armed, and no native owner is present. So the preset only has to load the shader (**one feed preset**); native titles and menus/OFF no longer pay for 84 optical-flow passes. Feeder quality is below native; **use 2x on old games**.
2. **One universal INI:** 157 keys, no dead keys; `Feeder=1`, all NGX/FFX/FSR2 hooks on; defaults **2x** (`XeFGFrames=1`), `NRScale=0.75`, `StructureStrength=1.0`. FSR2 keys are gated, so titles without FSR2 no longer pay for them.
3. **Declared-depth ARM:** if the game declares depth natively, no depth tap and no optical flow are needed. CP2077 16:03 (empty preset): `DECLARED-ONLY ARM`, R87 98.36%, DMA 4.39 ms; RE4 17:19 also verified.
4. **Big cleanup:** old Calib calibrator retired; old census / tap-learning / R280 / probes deleted. Binary 2,254,336 → **2,001,408 B**; net ~7,000 source lines removed; ctest 9/9.
5. **Stability / GTA6:** re-arm fixed; Feeder admission resets per arm (native ↔ Feeder in one process); GTA6 LMB ghosting/judder traced to **LMB's own frame limiter** — normal with `frame_rate=0`.

### Titles tested this cycle

| Title | Final build BFB917AF (RE4/BO3 ran; others updated, pending a run) |
|---|---|
| RE4 | **Pass**: feed shader auto-OFF, no guides; `DECLARED-ONLY ARM`; R87 98.63/99.16%; XFG 5x; ERROR=0 |
| BO3 | **Chain passes**: auto-OFF at startup → auto-ON at End → guides READY, owner=feeder; R87 24.84→92.78%@4502 (cumulative, still rising; last 300 frames ≈97.3%); DMA 9.60–9.99 ms; XFG 3x; ERROR=0. 17:14 same config after re-arm 98.07–98.08%; 4K heavy load can still hit the bad window |
| CP2077 | updated, pending; earlier empty preset: declared-depth ARM, R87 98.63→98.36%, DMA 4.39 ms |
| FF7 Rebirth | updated, pending; earlier R87 79→92.31%, DMA 6.30 ms, 5x |
| Sekiro | updated, pending (feed preset with `CAMERA_MODEL=1`; earlier used plain feed); earlier 2x R87 92.78→99.41%@4801 / 99.22%@5401, DMA 6.66 ms |
| GTA6 (LMB edition) | updated, pending; passed repeatedly this cycle, normal after removing LMB's frame cap (R87 99.87/99.92%) |
| GTA6 (vodka edition) | **updated architecture not tested on vodka** (old build passed) |

> **GTA6 LMB / vodka reminder:** when using MGPU Bridge frame generation, **do not use the launcher's built-in frame limiter — best with no cap at all** (LMB: `lmb.toml` `[display] frame_rate = 0`). A cap decouples frame cadence from the guides and produces ghosting/jelly.

### Utilisation safety margin (important, especially Feeder / frame generation)

- **Game / render GPU (GPU0): keep it below 90%.** Leave headroom with a frame cap / frame limiter, or by lowering graphics load. When GPU0 is saturated, Feeder's optical flow also competes on GPU0: **the source frame rate can drop to about half, and frame-generation quality becomes much worse**.
- **Neural GPU (GPU1): keep it at 80–90%.** Do not peg it at 100%. When the neural card is saturated, NR and frame generation may not finish within the same source-frame interval; overruns cause **occasional dropped frames and stutter**.
- **GTA6 LMB / vodka:** do not use the launcher's built-in frame limiter (known to cause ghosting / jelly). Use an in-game / other frame cap or lower graphics load to keep GPU0 below 90%.

### How to use (three steps)

1. Unzip: there is only one feed preset (`game_root\ReShadePreset.ini` already is it); no preset selection.
2. `powershell -ExecutionPolicy Bypass -File .\deploy.ps1 -GameDir "<game dir>"` (backs up replaced files; no `-PresetFile` needed).
3. Start the game → **press End once you see the real picture** → wait for the bridge; change quality/RT with End OFF→ON; run `check.ps1` after exiting.

**Full version (per-title numbers, preset/optical-flow notes, known issues) → [docs/UPDATE_20261227_EN.md](docs/UPDATE_20261227_EN.md).**

---

> **The sections below are the technical record from 2026-12-24 onward, kept for reference/reproduction. First-time readers can start with the player summary above.**

## 2026-12-24 — clean-060 architecture overhaul: the big picture

**This is not just a "manual arm" patch.** clean-060 turns the main path from "several publishers merge into one table; each consumer reads its own view; timeouts guess the arm" into **one chain: adapter selection → contract owner → same-frame capture → one frame ledger → one GuideRecord → NR/XeFG consumers**. **Manual End + clock-free fresh arm is only the final hand-back of the re-arm control to the player.** The layers:

| Layer | Before | Clean-060 |
|---|---|---|
| **Selection / card identity** | output count, display ownership, names, preferences and single-candidate shortcuts | Game's real D3D device LUID + physical identity only: R = actual render GPU (any vendor); N = the other physical NVIDIA that can host the current NR backend; displays do not decide. Optional `mgpu.selection.ini` BDF override. 88-check policy tests + fault injection; CP2077 auto and manual runs; AMD/Intel render + three-GPU only policy-tested. |
| **Contract ledger / single writer** | several publishers merged into `calibrator::table` in one frame; stale owner/instance/geometry, tables and handles could survive; | New `contract_owner.hpp`: one accepted owner per stream/epoch; table carries epoch/commit/instance/provenance; owner/instance/geometry change → `EPOCH LOST`, no automatic source switch, no tap/census/carry fallback. Epoch starts at request; sizing/arm waits for a bound owner's current declared handle/geometry; `R103` clears override on pending/lost; tombstones; late contracts refused. Strict depth/MV are a same-frame pair: missing/failed/refused/foreign handle → whole pair withheld with a named reason. |
| **Frame ledger / one transport** | fields/flags spread across seal, old `g_xfg_guides`, `xfg_frame_meta`, `g_pipe_snap` views; | **Seal v4 (512 B stride) transport record**: owner/epoch/commit/pair + colour/depth/MV extents/formats/states/handles + optional jitter/mvscale/camera, over the shared heap/fence; `OWNER FRAME complete/reason/pair`; `R63`/`R78`/`R139b` reconcile. Removed old XeFG atomic staging/seqlock/snapshot views (11C8). New `R188` depth churn, `R825` publication-ticket freshness, `R486d` provenance labels, A0/A1 field trace (A1 opt-in pilot). |
| **One GuideRecord for both consumers** | NR read GPU1 local flags + live table; XeFG read its own snapshot; two authorities; | Per-frame `xfg_guide_record` (16-deep ring): GPU1 unpack writes the **raw half** (independent of XeFG handover); next poll `seal_consume` merges seal v4 owner/epoch/commit/pair + optional jitter/mvscale/camera and finalizes. **NR reads only the raw half of the same record** (not local `*_slot_valid`/`r331_*`), **XeFG tags only the delayed finalized record**. `[GUIDE][NR]` reports lookups/seen/raw/bound/handle_disagree. NR optional jitter/mvscale/reset still use live table; camera still has no frame identity — stated boundaries. |
| **Guide lifetime / Pipe=2** | double-buffered guide textures could be overwritten by the CopyQueue f+1 prefetch before tag; | `Pipe=2` timing preserved; with Pipe=2 + XFG handover, **cancel the f+1 CopyQueue lookahead** (normal/LateLatch/latch), keep current-frame CQ unpack; `[GUIDE][LIFE] skipped_fplus1_prefetch`. 6001 run: skipped=9001 pipe=2, `R78u cq calls=8928 = inline=8928`, R63/R78 normal, tags9001 fails0. Cost (lost overlap/rhythm) not causally measured with a display-layer meter; flip queue work is paused, not implemented. |
| **Arm / epoch lifecycle** | AutoArm 600 frames + 3 s idle; strict `240 pending→no-contract`, first-frame lock, `STABLE_NEED=240`, `DepthHoldMax`/`MVecHold*` automatic fallbacks; no-contract by timeout; | Manual **End** default (`ArmMode=manual`), End OFF/ON latch + **clock-free fresh arm**: startup OFF shows native game; ON waits for accepted owner/depth/MVec with no timeout (End cancels); OFF drains and `stream_release(true)` frees arm-scoped resources while keeping device/present/XFG handover; ON rebuilds NGX features (reusing the process NGX session, destroying old params), transport/NR, then arms at the new geometry; XFG re-enables on the first guided present. Strict paths no longer change route on 240/STABLE/DepthHold/MVecHold timers; no-contract only by explicit legacy config; pending never auto-locks no-contract. |
| **External scene notifications / request sources** | panel START NOW and REFramework `mgpu_re_arm_now()` shared `ui_request_arm()`, so manual mode could be armed by an external scene notice on the menu/temporary geometry; | Split panel `ui_request_panel_arm()` from external `ui_request_arm()`; manual ignores external (logged once); only `ArmMode=auto` accepts it. `re_provider` logs the external source. Fixes RE4 menu auto-arm → 1920→2560 `EPOCH LOST` / initial flash. |
| **Multi-contract / recognition expansion** | NGX/FFX/FSR2/legacy + RE Scene as guide owner, but Ffx B-chain and RE provider both published; A3 low-res Scene view could poison the owner; TAA/LUMA only tap/heuristics; | RE Scene `src=5` is a guide owner; when B chain is the sole owner (`FfxBackend=1`/`FfxReplace=2` and chain armed) RE provider no longer publishes a second table; RE4/A3-only secondary Scene view is rejected against the main view baseline; RE4 second FSR2 view is rejected by stream output screen area. **LUMA/TAA are WIP identification extensions**: `LumaId=1` read-only shader/binding ID (publishes nothing); `TaaProfile=re2` A2 identifies/logs only (`publish=0`, not an owner); `mvec_census` RT/CB/camera checks and `dx11_producer` changes are groundwork for the DX11/TAA no-contract path. **TAA A2/LUMA are not contract owners yet; no-contract TAA requires explicit legacy config (`DepthContract=0`, `DepthSource=0`, etc.); no automatic no-contract fallback.** |
| **Diagnostics / tests / cleanup** | counters not reconciled; old `g_xfg_guides`/frame_meta/pipe_snap views still present; no unified owner frames/negatives; | `OWNER FRAME` + reason enum, `OWNER REQUEST/BOUND/LOST`, `EPOCH LOST`; `ContractFault=depth/mv` negatives live-tested on FF7 FSR/FFX (no arm/no publish/whole pair withheld); `R825` freshness (publication ticket, Reset consumed once); `R188` churn; `R486d` CONTRACT/COPY label fix; CQ/guide lifetime counters. 11 offline exes exit0 (owner rearm 390 checks, pending97, A3 96, fix2 92, base85, selection88, aob/camera/ffx guards PASS, legacy adapter/panel exit0); owner fault injection exit1. |

### Design rules now in force

- **One chain, four things**: real render GPU R → the game's actual contract declaration → fields captured for the same frame → one transport/ledger → NR and XeFG on GPU1 read the same read-only view → existing present chain. No new generic FrameAuthority class framework; keep ReShade add-on, GPU0 staging, shared heap, seal/fence and the existing present chain.
- **One frame, one writer per role, one publication, two consumers read the same data**: depth/MV/colour each have exactly one source; the producer decides whether a frame is committed; consumers only do their API adaptation and memory/sync safety checks, not another vote or field patch.
- **Same-frame proof**: not "latest evaluate", "last frame still warm" or "zero field looks still"; accepted fresh table + actually landed handle/copy + owner/epoch/commit/pair. Missing required fields withhold the whole pair; optional jitter/camera absence does not veto or fabricate.
- **Policy upstream; clocks do not guess routes**: selection, owner, route, completeness and commit are decided before consumers; strict routes change only by events (owner/epoch/declaration/End), not 240 frames, 3 s, 600 frames or "no table yet".

---

## 2026-12-27 · Old Calib installer retired; only NGX table capture remains

- **`Calib` / `CalibRung` / `CalibProbe` are deleted from the source and active Ini files and are no longer read.** The old calibrator swapped import slots, scanned/wrote cached pointers in data sections, and ran private-copy probes; it repeatedly crashed games. That installer, its scanner/probes and `TraceNvapi` are removed from `calibrator.cpp`.
- **The reusable table path is kept:** `calibrator::capture()` / `store_table` / `read()` / the contract owner ledger / `publish_external()` shared by FFX/FSR2/RE/Feeder. **NGX capture is now fed only by the `NgxHook=1` inline hook, always live on every Evaluate** — no Calib mode, no latch mode, no installer fallback. With `NgxHook=0`, or a build without inline hooks, there is no NGX table capture.
- New logs: `[R377] NGX TABLE CAPTURE ARMED BY INLINE HOOK (always-live, source=inline-NGX)` and `[R101] CALIBRATOR mode=live source=inline-NGX | creates=… releases=… live=… … evaluates=… captured=… eval-copies=…`. Legacy fields `rung/site/slots/data-slots/modules/gpa-calls/resolved` are removed.
- `assets/mgpu.ini` had the keys stripped; CP2077's 09:10 run confirmed table capture still works (`mode=live source=inline-NGX`, captured rises with evaluates, eval-copies reaches 99 after arming). **At 09:19 the same `B274…` addon was deployed to Sekiro, RE4, FF7 and LMB (root), and their active `mgpu.ini` keys were stripped; these four await user regression and are not yet marked validated.** LMB's old bridge under `bin\` is left untouched; the active root `larp.exe` takes the new addon. Other games still carry older addons and temporarily keep `Calib=0`: old binaries default an absent Calib to 2 and would re-enable the memory-writing installer. Replace the addon and validate per title before stripping its key. Old backups/reports remain historical; do not restore the old keys into new configs.

---

## 2026-12-27 · Residual tap/census cleanup (`AUDIT_0830` follow-up)

- **Tap compatibility layer and stale error screens removed:** `probe::tap_state()`, `set_tap_self_enable()`, `note_scene_size()`, GPU1's `ui_set_tap_state()` / `ui_set_game_fx_absent()` and all call sites; the E201–E204 screen macros and the E203/E204 branch. The always-true `tap_state < 0 → ERROR 204` path is gone.
- **Old content probes/experiments removed:** `[R486]` vector window, `[R257]` three-shot unit probe, `[R811b]` depth window, `StopReset` (R141g) and the `StrobeCalib/StrobeHold` R338 12-step stepper with their state/readback/scheduling/logs/startup text. `MVecProbeEvery`, `DepthProbeEvery`, `StopReset`, `StrobeCalib`, `StrobeHold` are no longer read. `MVecLatchOffset` (still-live R338 latch) stays. `R244` depth-polarity self-check stays because it still performs the F32 self-heal; `DepthFunnel/DepthCarry`, `R118` auto-eval fallback and `MVec=1` synthetic control stay because current routes/controls still use them.
- **Dead code:** removed write-only `stream_state` members (`own_route_*`, `depth_tap_a1_blocked`, `rw_idle_at`, `swapguard_said`, `mvec_fills`, `nrs_ev_fresh`, `mvec_gate_skips/mvec_carried`, `contract_fault`) and two old `#if 0` blocks (flip-thread, RE A3 copies). A member scan confirms no remaining write-only fields.
- **Ini:** `assets/mgpu.ini` drops `MetaProbe`, `MVecProbe`, `MVecTap`, `StrobeCalib/StrobeHold`, `MVecProbeEvery/DepthProbeEvery`, `StopReset` and the old `MVecSweep/MVecUnits/MVecExtract/MVecSource/MVecPin` dead-key docs; obsolete 0.2.x `reference/mgpuPERFORMANCE.ini` and `mgpuQUALITY.ini` are deleted. Active configs of current-build games (CP2077, Sekiro, RE4, FF7, LMB root) drop dead keys and their comments (CP/RE4/FF7: only StrobeCalib; Sekiro 21 keys; LMB 18). Configs of games still on older addons are untouched.
- **Validation:** ALL_BUILD and ctest 9/9; binary string scan confirms no `[R486]/[R257]/[R811b]`, `StopReset`, `StrobeCalib`, `MVecProbeEvery`, `DepthProbeEvery`, E203/E204, ERROR 203/204 or `tap_state` text remains.
- **Deployment state:** `1C89…` is the cleanup candidate; `C0BB…` adds the LMB depth-stride fix (confirmed live in the 10:02 run: `DEPTH CONSUMER STRIDE ADOPTED`, zero old uncopyable WARNs); **D743…** adds NR guide-resolution matching + MVLowRes scale correction (explicit `NRGuideMatch=1`), **currently deployed to LMB root only** (root `larp.exe` untouched; LMB config adds `NRGuideMatch=1` and keeps the user's `NRPreset1=1`); CP/Sekiro/RE4/FF7 still have B274. See [LMB depth-stride](<C:/Users/Administrator/Desktop/dlss5/40_reports/DIAG_20261227_1000_LMB_DEPTH_STRIDE_ZH.md>) and [LMB NR guide resolution](<C:/Users/Administrator/Desktop/dlss5/40_reports/DIAG_20261227_1035_LMB_NR_GUIDE_RES_ZH.md>); D743 awaits LMB real-game confirmation.
- **CLOSED 10:45 (user's live A/B):** the LMB artifacts/jelly are caused by **LMB's own frame limiter: `lmb.toml [display] frame_rate=30`**; setting `frame_rate=0` makes it normal. Neither D743's guide-resolution/MVecScale changes nor C0BB's RowPitch fix is the main cause; they remain unproven experiments/code hygiene and must not be claimed as fixing LMB. See [CLOSED_LMB_FRAMERATE_LOCK](<C:/Users/Administrator/Desktop/dlss5/40_reports/CLOSED_20261227_1045_LMB_FRAMERATE_LOCK_ZH.md>).
- **11:00 live state (supersedes the two bullets above):** per user request all LMB-specific changes were removed (`gpu1_context.cpp` R376d RowPitch fix / R850 guide-match / MVecScale correction and the `feeder_provider.cpp` scope-log fix); `src/` is restored to the **1C89** post-cleanup snapshot (`00_backups/20261227_0957_before_lmb_depth_pitch_fix/src`, per-file diff=0). Clean rebuild `E45F…` differs from archived 1C89 only by 14 bytes of embedded build-time string; ctest 9/9. **Deployed the archived `1C89F62A…A345` (2,017,792 B) + one identical INI `7CC6E0F9…2000` (61,235 B = current RE4 `mgpu.ini` verbatim + appended `Feeder=1`) to six targets: CP2077, BO3, FF7, LMB root, Sekiro, RE4.** No per-game tuning. Backup: `00_backups/20261227_1100_before_uniform_1C89_deploy/`; package `60_packages/20261227_1100_UNIFORM_1C89_REGRESSION/`; report [UNIFORM 1C89 deploy](<C:/Users/Administrator/Desktop/dlss5/40_reports/DEPLOY_20261227_1100_UNIFORM_1C89_REGRESSION_ZH.md>). Awaiting the user's six-game regression; not accepted yet.
- **11:25 live state (supersedes the 11:00 binary; INI unchanged):** the uniform INI brought `FfxBackend=1/FfxPassProbe=1/FfxFsr2Hook=1` into every title, and in 1C89 either `FfxBackend` or `FfxPassProbe` registers the FSR2 pass-anchor's 11 ReShade hot-path events + slot/resource catalogue in **all** games. CP2077/BO3/FF7/Sekiro have no FSR2 pass (`FSR2 PASS SEEN=0`); old CP/BO3/FF7 logs had anchor=0, new logs have 1/1/4 `R381k ANCHOR` (FF7 reloaded the addon four times) and 256/256/153/133 `R381g` unknown passes. RE4 is a real FSR2 title (10 passes / 10 `R381o REPLACE`), so its anchor was legitimate. **Candidate D62E** adds a `g_profile_pass_seen` atomic gate in `fsr2_core`: until the first pass of the active profile is initialized, bind/push/dispatch/barrier/copy/resource hot callbacks only do an atomic early return (`init_pipeline` still detects the pass; `FfxDumpOnce`/TAA keep the old full path); real FSR2 titles open the gate after their pass initializes. **All six targets now run D62E `D62ED19F…7082` (1,998,848 B) + the original uniform INI `7CC6E0F9…2000`.** Backup: `00_backups/20261227_1125_before_anchor_gate_CP_BO3/` and `..._remaining4/`; package `60_packages/20261227_1125_UNIFORM_D62E/`; report [FSR2 anchor gate](<C:/Users/Administrator/Desktop/dlss5/40_reports/DIAG_20261227_1125_FSR2_ANCHOR_GATE_ZH.md>). **The FF7 “NR dropped → XeFG misaligned” chain is not yet directly proven by logs (XFG gap=0/framesPresented=5; R87 88.21%@1 vs old 71.12%@1); what is proven is the anchor hot path and worse SEAL lat (50–73ms vs 30–47ms). Awaiting retest; not accepted yet.**
- **12:22 rollback state (supersedes above; investigation stopped):** per user request, source and all six targets are rolled back to **END-unify complete / pre-calib**. Source = `20_builds/20261227_0828_END_UNIFY_FINAL_2B30/src` (= `00_backups/20261227_0838_before_calib_purge/src`), binary 2B30 `2B302708…31D5` / 2,039,296 B (CP 08:22 END-unify run). CP = 2B30 + 0838 `CP2077.mgpu.ini` (69BBF72D…, XeFGFrames=1, Feeder=1, NgxHook=1, NRScale=.80) + old ReShade.ini/2/preset (ACA8AB25…, DLSS5_Feed enabled); FF7/RE4 = 978DC4B7 + 0919 backup ini; Sekiro/LMB = 82857303 + 0919 backup ini; BO3 = FE1069D5 + 1100 backup ini/ReShade. Pre-rollback state backed up in `00_backups/20261227_1225_before_END_2B30_rollback/`. Report [ROLLBACK END 2B30](<C:/Users/Administrator/Desktop/dlss5/40_reports/ROLLBACK_20261227_1225_END_2B30_ZH.md>). **Boundary:** 2B30 was only validated on CP at 08:22 Balanced; other titles are their own pre-calib builds and were not re-run; no fix is claimed.

---

## User-visible behaviour (the last step): manual End arm; live quality/RT changes

**In one line:** the bridge no longer arms itself. Start the game, enter gameplay, press **End** to arm. To change DLSS/FSR quality, FSR mode or RT in-game, press **End OFF → End ON** for a fresh arm on the new owner/geometry — no game restart.

**Simplest player rule:** **wait until you see the actual game picture, then press End** — no need to wait long or read logs first. If the game renders normally, roughly 80–90% of the time it has native upscaling and will provide its vectors/depth; if it has no native upscaling (or no such declarations), that is the case for the **Feeder fallback**. For actual verification, read `OWNER FRAME` / `R63` / `R78` in the log.

### Read first: manual arm (default)

- Startup is **OFF**: the bridge window is hidden and you see the native game. `AutoArm=1` is **ignored** in manual mode. The default RE4 `mgpu.ini` does not spell out `ArmMode`/`ArmKey`; the code defaults are **`ArmMode=manual`, `ArmKey=End`**.
- Enter playable gameplay, press **End** once → fresh arm waits for an owner/depth/MVec with **no timeout**; success is `[MGPU][ARM] fresh arm has a sealed frame`.
- Press End again → OFF (drain, release arm-scoped resources, keep device/present/XFG handover); press again → ON, rebuilt for the current owner/geometry.
- **Do not press End in the title/loading/menu screen**: that arms on temporary geometry; entering gameplay then causes `EPOCH LOST`/withheld guides until you press End OFF→ON. Staying on the title screen consumes no timeout.
- Optional: `ArmMode=auto` enables AutoArm + external REFramework notification; `ArmKey` is configurable (default End). Manual is recommended.

### Change upscaler quality / RT in-game: End OFF→ON, no restart

Changing DLSS/FSR quality, FSR mode or RT changes the declared owner's instance/geometry → `EPOCH LOST`. Press End OFF (drain; release old arm-scoped resources), then End ON (new epoch; reuse the NGX session, destroy old params, rebuild NGX features/transport at the new geometry; XFG re-enables on the first new-guide present).

- Covered: **render-side** changes inside gameplay (upscaler quality/mode, RT) with the output swapchain unchanged.
- Not covered: changes to the actual display resolution/fullscreen mode that rebuild the app swapchain; use a restart or a chain re-arm for those.
- RE4 5892 evidence: 4 End OFF/ON cycles, 5 arms, 4 NGX-session reuses, 10 `CreateFeature Success`, 4 `DestroyParameters Success`, 5 XFG generation enables; final `OWNER FRAME complete=yes pair=both`, `XFG GUIDE pair=1`, `tags=4201 fails=0`.
- **2026-12-27 End-lifetime fixes (CP2077 runs)**:
  - A fresh arm now proves the `CreateFeature` init fence by re-reading `GetCompletedValue() >= target` instead of trusting the shared auto-reset event's first wake. The 07:42 log caught target=2 / completed=1 / wait=WAIT_OBJECT_0; after the fix repeated End OFF→ON cycles no longer TDR.
  - **Feeder admission is now arm-scoped**: an explicit End ON advances the provider-selection epoch (`reset_serial`, clearing the previous arm's `lost_src`). Feeder consumes that token on the game thread, re-reads `Feeder=1`, clears its local native veto, marks its first table `reset=1`, and holds back its first preparation so an active native publisher gets one frame to win. **Within one arm/epoch the single-owner rule is unchanged and native still makes Feeder yield.**
  - Same-process CP2077 loop measured: NGX/DLSS → End → **TAA then Feeder binds** (`BOUND owner=8`, `CONSUMER READY owner_src=8`) → End → **back to DLSS restores NGX** (`BOUND owner=1`, `CONSUMER READY owner_src=1`). See `40_reports/END_LIFECYCLE_20261227_0800_ARM_SCOPED_FEEDER_ZH.md`.
  - Boundaries: hook/event registrations selected at startup (`NgxHook/FfxHook/FfxBackend/TaaBackendBridge/TaaProfile/DepthTransport`, etc.) are still not hot-switchable. XeFG's cold-start `XeFG=0` → later `1` → End late-handover code exists but was not independently exercised; the warm rearm, `XeFGGen`, and rate paths were not exhaustively covered either. After changing guide source/provider, check `genResult` — a visible bridge picture is not proof that interpolation is still running.

### More runtime details

- **Contract owner ledger:** under strict config (`DepthContract=1` or `DepthSource=1/4`) each stream/epoch binds one depth+MV owner; missing field/copy failure/size refusal/unowned handle withholds the whole pair — no per-field tap/census/carry fallback; owner/instance/geometry change → `EPOCH LOST`, re-arm only via an explicit new epoch.
- **No clock-guessed routes:** strict paths no longer have `240 pending → no-contract`, `STABLE_NEED=240` or automatic `DepthHoldMax` fallbacks; no-contract is an explicit legacy configuration (`DepthContract=0`, `DepthSource=0`, etc.); `pending` never auto-locks no-contract.
- **CP2077 menu churn:** `handle_set` is now a rolling recent window (32): evict oldest when full, always admit the new handle; owner/epoch/instance/geometry rules unchanged. B7AA with 60+ menu switches: `depth-handle-not-owned=0`, `ERROR=0`, `EPOCH LOST=0`, `R188=164`, `tags=2401 fails=0`; no flicker, frame generation normal.
- **External scene notifications are not operator input:** REFramework `mgpu_re_arm_now()` and panel START NOW use separate request channels; manual ignores external (logged once), only auto accepts it. Fixes the RE4 menu auto-arm → geometry-loss → initial flicker.
- Also: single-owner RE provider guard, adapter-selection interface, shared NR/XeFG GuideRecord, Pipe=2 guide lifetime (no f+1 CQ lookahead), `R188` depth-churn telemetry. Details in [2026-12-24 update](docs/UPDATE_20261224_ZH.md) and `CHANGELOG.md`.

### Verified / boundaries

| Build | Game / path | Result |
|---|---|---|
| **B7AA** | CP2077 / NGX | manual End; 60+ menu switches: `depth-handle-not-owned=0`, `ERROR=0`, `EPOCH LOST=0`, `R188=164`, `tags=2401 fails=0`; no flicker, FG normal |
| **B7AA** | FF7 Rebirth / FSR(FFX)→DLSS(NGX) | multiple manual End cycles; both owner=ffx and owner=ngx frames `complete=yes`; user reports no visible regression (two old f=2,3 BAD MAGIC log lines remain) |
| **6F22** | CP2077 / NGX | `depth-handle-not-owned=0`, `ERROR=0`, `R188=112`; no flicker, FG normal |
| **5892** | RE4 / FSR2→DLSS | 4 End OFF/ON, fresh arm, NGX session reuse, XFG pause/resume, final complete/both |

**Boundaries:** render-side changes only (output swapchain unchanged); under strict config a missing owner waits/withholds (no automatic no-contract fallback); **no-contract TAA** needs explicit legacy config (TAA A2/LUMA currently identify only, not owners); **CP2077 built-in FSR2.1/TAA** is outside the FFX hook — use DLSS (NGX) or the Feeder fallback (the old `MVecTap`/candidate census is removed; there is no tap fallback); rolling handle window 32 always accepts the current fresh handle and rejects handles that fell out of the window. Not a universal game matrix.

**Packages (defaults = the RE4 deployment files):** full `MGPU_Bridge_pack_20261224_full.zip` (278,088,940 B / 43 files / SHA-256 `dcd2af6d…112304`; B7AA addon, RE4 `mgpu.ini` 62,229 B / `FBD4EE1A…028B2`, `panel_simple.txt` 7,433 B / `B42E8471…19809` — 33 control rows all registered + 33 `ui.*` labels, REFramework/ReShade/DLSS/XeSS libraries, depth tap, runtime, docs/scripts/source); lite `MGPU_Bridge_pack_20261224_lite.zip` (14,865,952 B / 27 files / SHA-256 `4f64aa81…7643d6`; REFramework `dinput8.dll`, addon, config, panel, `re2_fw_config.txt`, depth tap, docs/scripts/source; no large runtimes). Both include `deploy.ps1` (auto backup `*.bak_<timestamp>`) and the new 7-criterion `check.ps1`. Install: close game → copy `game_root\` next to the exe → in gameplay press End → verify.

> **The entries below are the historical changelog (2026-12-08 and earlier).** Statements there about REFramework/AutoArm automatic arming are superseded by the manual-End default above; kept for traceability.

---

## 2026-12-08 (cont.) — evidence discipline on the FFX route (`fsr-evidence-20261208`)

 (`fsr-evidence-20261208`)

**One line:** no new capability; this release makes the FFX (A-stage) route's instruments and conclusions *provable*. Six changes, each with its own log line.

| Piece | What it does | Evidence (log) |
|---|---|---|
| **Bounded injection** | `FfxDescTest=1` refuses only the first N upscale frames (`FfxDescTestCount`, default 1), then publishes normally | `desc-bad=1` and `published` keeps climbing (the old build: `desc-bad=2276 published=0`) |
| **Create-time ceiling** | `maxRenderSize` / `maxUpscaleSize` are now guard fields: a dispatch ABOVE either is refused, one below is legal (dynamic resolution) | `render-exceeds-create` / `upscale-exceeds-create` |
| **Debug view** | `DRAW_DEBUG_VIEW` set ⇒ the frame is not published, not handed to the lanes, not fed as a camera | `[R381] FSR DISPATCH DRAW_DEBUG_VIEW`, counter `debug-view=` |
| **Lens line** | the five lens keys are read in `init()`; the one-shot prints at the first frame, at the first usable tuple and on change; new `implies hFOV=`; `FOV SUSPECT` only for a vertical fov no camera has | KCD2: `fovY=1.2492 rad (71.57 deg) … implies hFOV=105.00 deg at aspect 1.808` |
| **A title verdict needs a contract** | `[R311e]` now writes `MVecTap=0 + MVecExtractOff=1`; both "close the vector lane" writes require that some producer published a contract in this session | `is NOT written (no contract was observed in this session)` |
| **Non-NVIDIA render device** | `FfxBackend=1` warns once when the game's device is not NVIDIA (diagnosis only, nothing refused) | `FfxBackend=1 ON A RENDER DEVICE THAT IS NOT NVIDIA (vendor 0x…)`; absent on an NVIDIA render card |

**Why this release exists.** On KCD2 one run on 12-07 produced frames (`framesPresented=2 genResult=0`) and every later run did not (`-14`, then `gen_enabled=0`). The cause was one ini key: a fault-injection arm refused every FSR frame of its session, the contract table stayed empty, a module wrote "this title has no vectors" into `mgpu.ini`, and each later launch demoted the vector lane to synthetic 30-38 s before the title's own FSR context existed. Both fixes (bounded injection, no conclusion without evidence) are title-blind and vendor-blind.

**Measured.** Injection arm: `desc-bad=1`, then `published=81 → 1281`. Normal arm: `desc-bad=0 | debug-view=0`, `xfg_note_mvec=577 → 2377`, `presents=2400 framesPresented=2 gen_enabled=1 genResult=0`, `[R63] 2701/2701`, `DEVICE_HUNG 0`. Offline guard self-check: `RESULT: PASS (0 failures)`.

**Not yet demonstrated:** a title that actually asks for the debug view, a non-NVIDIA render device, a degenerate-first-frame title, and the R2 injection arm. See [`docs/UPDATE_20261208_ZH.md`](docs/UPDATE_20261208_ZH.md).

## 2026-12-08 — FSR 3.1 / 4.x coverage becomes provable instead of guessed

**One line:** FSR 4 and FSR 3.1 **share the FFX API and the same 432-byte upscale dispatch layout** (checked field by field by compiling AMD's v1.1.3, v2.1.0 and v2.4.0 headers); what actually changed between them is the **create-time version negotiation**. So "can this FSR game be picked up" depends only on **whether it goes through the FFX API**, not on the FSR major version.

### Three new pieces

| Piece | What it does | Evidence (log) |
|---|---|---|
| **A1 pinned at build time** | SDK pinned to `7539ae8b` (tag v2.4.0, `FFX_UPSCALER_VERSION=4.1.2`); 12 new `static_assert`s cover the dispatch's exposure/sharpness/camera/flags and both create-time max sizes — **a layout change fails the build** | startup line `FFX_UPSCALER_VERSION=0x01001002 (4.1.2 …)`, `sizeof(dispatch)=432`, `sizeof(resource)=48` |
| **A2 reads the version at run time** | walks the create descriptor's pNext chain (≤8 links, bounded + SEH) for `0x0001000B` and decodes `major.minor.patch`; **3.1.x-era titles never send it**, so "not seen" is reported as "the title does not negotiate" | `UPSCALER VERSION: the title requested …` or `… sends no version descriptor … (1 pNext link walked)`; `version table: 3.x/4.0.x/4.1.x -> layout_432` |
| **A3 descriptor guard** | nine named checks before `publish_external` (four resources non-null / render>0 / upscale≥render / output extent / \|jitter\|≤1 / vector-format whitelist). Any failure ⇒ **nothing leaves this route for that frame**; the title's own FSR still draws | `UNKNOWN FSR DESCRIPTOR VERSION (type=0x00010001, hex=…, check=<name>)`; `desc-bad=` counter |

**Fault injection:** `FfxDescTest=1` makes the guard refuse every frame, printing **exactly one** `check=injected` alarm and freezing `published` — the switch that proves the alarm can fire (off by default).

**Offline self-check:** `tests/ffx_desc_guard_test.cpp` drives each of the nine checks into its own failure and proves a sane descriptor passes.

### A silent misread caught on the spot (the most valuable find this round)

`FfxApiResourceDescription::format` is **not** a `DXGI_FORMAT`: AMD maps the resource's DXGI format through `ffxApiGetSurfaceFormatDX12()` into its own `FfxApiSurfaceFormat` enum (which has no depth formats at all). Two independent sides of the same frame pin it down: the descriptor says `mvec=18` (AMD `R16G16_FLOAT`) while the resource itself reads `DXGI 34` (`R16G16_FLOAT`); the descriptor says `depth=8` (`R32_UINT`) while the resource reads `DXGI 44` (`D24_UNORM_S8_UINT`). A new `RESOURCE FORMATS` line prints both numberings side by side for the same four handles.

### Measured (same build `CB1E1ACC` / 2,148,352 B)

| Title | Reading | Verdict |
|---|---|---|
| KCD2 (FFX API) | `dispatch=710 upscale=710 published=710 desc-bad=0`, `[R63] 902/901`, `[R78] copies=902`, `[XFG] framesPresented=2 genResult=0`, `DEVICE_HUNG 0` | ✅ zero UNKNOWN lines |
| KCD2 (`FfxDescTest=1`) | one `check=injected` line, `published=0`, `desc-bad=2276`, consumers still 100%, `DEVICE_HUNG 0` | ✅ injection proven |
| RE4 (pass chain) | `[R381o] REPLACE accumulate #600`, `[R63] f=601 valid=601`, `[R78] copies=601`, `[XFG] framesPresented=5 genResult=0` | ✅ unaffected |
| DI2 (pass chain, legacy FSR2) | binary swapped, ini untouched (`FfxBackend=0`): `[R381] no FidelityFX API DLL is loaded yet`, `[R381f] HOOK LIVE via exe export`, `[R63] f=2701 valid=2701`, `[R78] copies=2548 missing=153`, `[R809c] kept=2542 stale=85`, `[XFG] presents=2400 framesPresented=5 genResult=0`, `DEVICE_HUNG 0` | ✅ (`[R63]`/`[XFG]` byte-identical to the 12-07 baseline; `[R78]` 94.3% vs 97.4%, different save/scene, not attributed) |

> Full detail: `40_reports/RUN_20261208_FSR_universality_ZH.md` (version table, coverage matrix, corrections log).

## 2026-12-07 — REFramework integrated (works for the RE Engine family)

**One line:** REFramework is built into the game process as the **A-side identifier** — every frame it publishes the Scene render layer's colour / depth / velocity (provider `src=5`, a peer of NGX/FFX/FSR2) — while the bridge keeps doing **B** (DLSS-NR) and **C** (XeSS-FG). The identification comes from the framework's SDK, not from per-title hard-coded data, so **in principle every RE Engine title REFramework supports** can run NR and frame generation. Measured so far on **RE2 (pure TAA)**, **RE4 (FSR2)**, **KCD2 (native DLSS, 24-bit declared depth)** and **DI2 (FSR2 2.2)**.

### Fixed in this build

- **Keyboard grabbed / Alt+Tab broken** = REFramework's `DInputHook` calls `Unacquire → SetCooperativeLevel(FOREGROUND) → Acquire` on the game's own keyboard device. The hook stays, its side effects are gone; `WindowsMessageHook` is no longer installed; the ImGui frame is never started.
- **Neural picture covered by the game window** = with `DispFollow=0` the bridge window asserts topmost only once, at creation. Public key `DispFollow=1` (re-assert while the game owns the foreground, `SW_HIDE` otherwise, so Alt+Tab works).
- **Uncertain arm timing** = the bridge used to guess (600 frames + 3 s of swapchain quiet). The framework now calls `mgpu_re_arm_now()` on the first gameplay frame (same entry as the panel's START NOW and the hotkey).
- **`MVecScale` sign**: `xess_fg.cpp` used to `fabs` the declared scale, feeding RE2's `(1476.5, -830.5)` as positive and inverting pitch; the signed value is passed through now.
- **Framework menu retired**: closed at startup (`MenuKey_V2=-1`, `MenuOpen=false`); the ReShade panel has exactly one tab, `MGPU Bridge`.

### Switching titles: no keys to fill by default

A3 goes through the REFramework SDK; `taa_ref_catalog.hpp` carries 14 titles' TDB / runtime layout / reflection names (`DepthStencilTex` / `VelocityTarget` / `HDRTarget` / `SceneInfo`, identical across the family) / velocity-decode branch. `MVecScale` is derived as `±render/2` (REFramework's `update_motion_scale`) and can be checked by the `[R258]` warp test. **No manual key is needed** unless the title is not in the table, you take the A2 TAA-pass route, or you want to override the derived value — `TaaProfile` only serves A2 (one row = one TAA pixel pass: `pass_id`, slots, scale/polarity); A3 does not need it.

### Verified 2026-12-07 (same build `520A1D3E` / 2,141,184 B / built 01:01:39)

| Title | Path | Key readings |
|---|---|---|
| RE2 (pure TAA) | A3→NR→XeFG | `[A3-PROBE] publish=1`, `[REP] publish=1 src=5`, `[P4.1] Init_Ext Success`, `[R63] mode=1`, `[R454] foreground follow ON` |
| RE4 (FSR2) | A→B→C | `[R63] f=4501 valid=4501 invalid=0`, `[R78] copies=4501 missing=0`, `[XFG] presents=4200 framesPresented=5 genResult=0` |
| DI2 (FSR2 2.2) | A→B→C | `[R63] f=2701 valid=2701`, `[R78] copies=2631 missing=70`, `[XFG] presents=2400 framesPresented=5 genResult=0` |
| KCD2 (native DLSS + 24-bit depth) | C | `[R376d] lane class=UNORM24`, `[R63] f=1201 valid=1201 class-rejected=0`, `[R78] copies=1201 missing=0`, `[R809c] kept=1185 stale=0`, `[R811b] src=declared fmt=46 zero=0.0%`, `[XFG] presents=1200 framesPresented=2 genResult=0` |

All four: `DEVICE_HUNG: 0`. KCD2's 24-bit declared depth (DXGI 44) now builds the lane by format class (`dst fmt=46`, 44→46 bit-exact) instead of falling back to the tap.

### Packages

- **`REFramework_pack_20261207_full.zip`** (full): 43 files / 418.9 MB, including `source\` (our REFramework and Bridge patches plus the reproducibility evidence);
- **`REFramework_pack_20261207_lite.zip`** (lite): 29 files / 24.6 MB (our code + config + panel + tap + docs only);
- Both ship `check.ps1` (seven criteria) and `SHA256SUMS.txt`.

## 2026-12-06 — FSR2 → DLSS (a native FSR2 title upscales with DLSS; the frame generator takes its guides from that evaluate)

**One line:** a native FSR2 title can have its accumulate dispatch replaced by DLSS, and the frame generator's depth/vectors come from the *same* DLSS evaluate (same frame, same handle). Players who do not convert keep the old FSR2-direct path.

### The three modules (this branch's structure)

| Module | Applies to | Does exactly one thing | Evidence |
|---|---|---|---|
| A | native FSR2 | FSR2 chain depth/vectors → contract → consumer | `[R381i] CONTRACT from the pass chain` + `[R376] ACTIVE … at the game's FSR upscale call` |
| B | native FSR2 | replace the accumulate dispatch with DLSS, then it is done | `[R381p] DLSS evaluate … Success`, `[R381o] REPLACE` |
| C | any DLSS title | take the contract at the NGX evaluate → consumer | `[R101] evaluates==captured`, `[R376] ACTIVE … at the game's DLSS evaluate` |

Only `A→consumer`, `B`, `C→consumer` are legal; `A+C` and `B+C` create two writers for one fact. With `FfxBackend=1` module A stands down automatically (the `b_replaces` gate in `publish_contract`).

### Deployment (one new mandatory file)

`nvngx_dlss.dll` must sit next to the game's exe. Without it: `[R381p] … capability: Available=0 … FeatureInitResult=0xBAD00004`, then `CreateFeature` returns `0xBAD0000B` and no frame is ever replaced. With it, the same build reports `Available=1`. The full package ships it; the lite package does not.

### Measured (2026-12-06, one box; build `2,108,928 B` / `7A8CAD52…`)

| Title | Path | Numbers | Picture |
|---|---|---|---|
| Dead Island 2 (FSR2 2.2) | A→B→C | evaluate 2400/2400 Success; `captured 2611/2611`; depth kept **2322/2402 (96.7%)**; vectors 2332/2402; `framesPresented=5 genResult=0`; no TDR | no artifacts, no flicker, no stripes |
| Resident Evil 4 (FSR2 2.1) | A→B→C | evaluate `#600` Success; `captured == evaluates`; depth kept **1197/1201, stale=0** (state 0xC0); vectors 1202/1201; `framesPresented=5`; no TDR | normal |
| Kingdom Come 2 (native DLSS) | C only | `captured 1880/1880`; vectors 1802/1801; `framesPresented=2 genResult=0`; no TDR | normal |
| Dead Island 2 | A only (`FfxBackend=0`) | depth kept 2023/2101; vectors 2031/2101; `framesPresented=5` | flicker gone; FSR2's own stripes remain |

~~KCD2's declared depth is 24-bit (`R24G8_TYPELESS`) while the lane is `R32_FLOAT`, so the format family refuses it (`refused: format 960`); the ReShade tap carries depth and the picture is normal — a pre-existing coverage gap, not a regression from this build.~~

> **2026-12-06 16:46 update (build `2,114,048 B` / `C8309E9D…`, not repackaged yet):** the sentence above is superseded. The lane is now built from the **format class of the source**: KCD2's 24-bit declared depth goes into a `R24_UNORM_X8_TYPELESS` (fmt 46) lane and is no longer refused. Measured in one run: `[R376d] lane class=UNORM24 lane fmt=46`, `[R376] copied 3360/3600` (the 240 difference is all pre-arm `not-armed`), `[R63] producer valid=3901/3901 class-rejected=0`, `[R811b] src=declared fmt=46 zero=0%`, `[XFG][HO] presents=3600 framesPresented=2 genResult=0`, zero `DEVICE_HUNG`. RE4/DI2 regression is in `40_reports/RUN_20261206_1700_KCD2_24bit_depth_class_ZH.md`. 44/45 cannot be the lane texture (44 is typeless, 45 is depth-only); 46 is the SRV-able member of that family — device readings and reasoning in §1.1/§2.3 of that report.

### Packages

- Full `FSR2DLSS_pack_20261206_full.zip` (278,089,350 B): add-on + `nvngx_dlss.dll` + `nvngx_dlssd.dll` + XeSS DLLs/models + ReShade + VC runtime.
- Lite `FSR2DLSS_pack_20261206_lite.zip` (951,081 B): add-on + ini + depth tap + docs only.


## 2026-12-05 — what was actually proven

**scRGB linear HDR (FP16, `dxgi=10`) games can now run NR with a display-referred colour bridge. They still cannot run XeSS frame generation on scRGB.**

If you want **HDR and XeSS-FG at the same time**, there are only two options:

1. **Find an HDR10 output path built into the game**, like KCD2's `r_HDRPipeline=2`. Switch the game to **HDR10 (`fmt24` / `R10G10B10A2` / PQ)**; only then can XeSS-FG take over. KCD2's own `r_HDROutput` callback overwrites `r_HDRPipeline=2` from `user.cfg`, so this build provides an optional, default-off, one-byte in-memory quirk for one exact `WHGame.dll` build (`Kcd2Hdr10=1`).
2. **Give up HDR in that game** and use XeSS-FG in SDR.

This is not our gate and not a driver bug. The DLSS Frame Generation and XeSS-FG developer guides both state that HDR is supported only as **HDR10 / `R10G10B10A2_UNORM` / BT.2100**, not FP16 / scRGB. XeSS-FG's guide says it verbatim:

> *"XeSS-FG provides support for HDR displays with the `R10G10B10A2_UNORM` pixel format. … must be in HDR10 / BT.2100 color space."*
>
> *"Please note that XeSS-FG does not support the FP16 HDR format and scRGB color space."*

`XeFgFormatGate=auto` therefore falls back to **1× on `fmt10`** — stable, no crash, no generated frames. It does not "fix" scRGB for FG.

---

## HDR support matrix

| Game output | NR (colour bridge) | XeSS frame generation | Notes |
|---|---|---|---|
| **SDR** (`fmt28` etc.) | not needed | **yes** | unchanged |
| **HDR10** (`fmt24`, `R10G10B10A2` / PQ) | not needed; the model sees PQ code values | **yes** | RE4 verified; recommended HDR + FG path |
| **scRGB linear HDR** (`fmt10`, FP16) | **yes** (automatic bridge) | **no** | XeSS-FG only accepts HDR10; gate falls back to 1× |
| **scRGB + built-in HDR10 path** (KCD2 `r_HDRPipeline=2`) | output becomes `fmt24`; bridge turns off | **yes** | KCD2 needs `Kcd2Hdr10=1` (exact build, in-memory quirk) |
| **scRGB, no HDR10 path** | yes | no | choose HDR without FG, or SDR with FG |

**How to tell:** look at `[P9.0] … dxgi=` in `ReShade.log`. `10` = scRGB FP16, `24` = HDR10, `28` = SDR. Do not guess from the game's menu.

---

## What this is

MGPU Bridge is a **ReShade add-on** (`.addon64`, log prefix `[MGPU]`), not a driver, not a game patch, and not SLI. The game finishes a frame; the add-on sends it to a second GPU for DLSS Neural Rendering and brings the result back for composition. It does not modify game files and does not require native DLSS support in the game.

**Two baselines:** upstream **0.6.0** is the starting point. `pr/060-xess-fg` is **not** "0.6.0 + an HDR patch". On top of clean 0.6.0 it first ported the four 0.5.1 lanes (vectors / depth / the game's own FG / depth carry), then added the window, panel, live-rate and R301 work, then XeSS-FG, and only then the HDR work. As of 2026-12-05, `0.6.0..HEAD` is **19 commits, 52 files, about +13.2k/−0.8k lines (including docs)**.

---

## What is different from 0.6.0

> 0.6.0's existing features (camera responsiveness, DLSS-G stability, dynamic mode, the path-tracing workaround, FSR FG, presets, VSync, launcher) are still there. The table below lists only what this branch **adds or changes**.

### Summary

| Subsystem | 0.6.0 | This branch (`pr/060-xess-fg`) | Keys / visibility | Evidence |
|---|---|---|---|---|
| **Vector lane** | basic path; provider label / merge / keep incomplete | provider label, two binding-path multipliers, merge rule, keep half; `[R78]` refills 5 fields | `MVec=3`, `MVecFunnel`, `MVecContract` | `scale=(1.000,1.000)`, ~45% carried, `[R139b] src=ngx`, fresh+keep=bound |
| **Depth lane** | no complete depth lane | `same_family` accepts the 4-byte plane inside DXGI 19/20/21 8-byte depth+stencil; four-layer net; per-door refusals | `Depth=1`, `DepthTransport=3/1`, `DepthContract`, `DepthFunnel` | `[R376] copied 962/1200`, `[R63] 100%`, `[R801] decisions=1200` |
| **Game's own FG** | `SignalAt` parsed only 0/1/2 | `SignalAt=3` conditional door: game FG active → effects-time, otherwise finish_present; `StopReset` | `SignalAt=3` | `[R141o] CONDITIONAL`, `game_fg_active=1`, `[R63] 100%` |
| **DF-11 depth carry** | door present, `tex_depth_keep` never created (dead) | create/release + `[R809c]` instrument; `DepthCarry=1` | `DepthCarry` | `[R809c] kept/used/stale`, `[R811b] src=carried` |
| **Window / mouse / foreground** | no Magpie hit-test or foreground follow | layered hit-through window, `DispFollow`, `Ctrl+Alt+F6` peek, `[FG1]` foreground hand-back | `DispHitThrough=1`, `DispFollow`, `DispClickThrough=0` | `[MP3] HIT-THROUGH`, `[R455]`, `[FG1] equal=1` |
| **Panel / HUD / T5** | panel did not cover the new keys; T5 logged every frame | 6 replacements, 73 rows, zero unknown IDs; T5 down to 23/run; `FgHud` frame-rate HUD | `PanelSimple=1`, `FgHud` | `[R330] 73 row(s)`; T5 10,804 → 23 |
| **Live rate / on-off** | some rate switching; FG on/off not ported | on/off hot switch, 2x–6x, `[GROW]`/`[SHRINK]` allocate/release intermediates | `FGLive`, `XeFGFrames`, `XeFGMaxInterp` | `[R372]` 3x takes effect; `[R341]` grow/shrink MB |
| **XeSS-FG** | none | Intel FG on the bridge's own chain: hand-over, 2x–6x, per-frame tags, `SetPresentId`, XeLL markers, five-site unlock | `XeFG=1`, `XeFGHandover=1`, `XeFGGen=1`, `XeFGUnlock=3`, `XeFGFrames`, `XeFGMaxInterp=5`, `XeFGSceneThreshold=0.7`, `XeFGGapResetMs=100` | 5× PBZ: 4.95× PresentMon, p50 6.068 ms, 14,336 calls, 0 warnings / 0 errors |
| **Depth-lane fixes** | n/a | lane format follows the tap, tag uses the common sub-region, a smaller source fits; removed `XeFGGuideCrop`/`DepthCapacity` | none | PBZ `size-rejected=0`, RE4 5× unchanged, zero `PRESENT HOLE` |
| **R301 adapter selection** | a cloned display adapter could make T2 refuse to arm | kernel PCI address (`D3DKMT_ADAPTERADDRESS`) distinguishes real vs clone; 162-line unit test | none | no refusal with a virtual display present |
| **FgCutReset / HWS** | none | title's history reset (rising edge) merged into `DLSSG.Reset`; read-only HWS diagnostic | `FgCutReset=1` | `[R341]` reset count; `HWS ON/OFF` |
| **HDR scRGB** | only followed the game's HDR; broken `fmt10` readback/pitch; model saw linear light | `64×4` pitch fix, sRGB+SoftKnee bridge, auto `NrHdrScrgb`/gate, white-point slider, KCD2 HDR10 quirk | `NrHdrScrgb=auto`, `NrHdrWhiteNits=203`, `XeFgFormatGate=auto`, `Kcd2Hdr10=0/1` | KCD2 scRGB NR; RE4 HDR10+FG; KCD2 HDR10+FG |

### XeSS-FG — the largest addition

- **Where:** `src/xess_fg.cpp` / `xess_fg.hpp`. `InitFromSwapChain` on the bridge's own window chain; per-frame tags for depth / mvec / back-buffer / constants; `SetPresentId` before Present; six XeLL markers; five-site unlock (table from Coldwood1026 / OptiScaler).
- **Range:** 2x–6x, one panel row off / 2x / 3x / 4x / 5x / 6x. `XeFGMaxInterp=5` is the baked ceiling; `XeFGFrames` is the current step. `XeFGSceneThreshold=0.7` and `XeFGGapResetMs=100` are keys and are printed on the GATE line.
- **Hard requirement `DcompOverlay=0`:** XeSS-FG needs a real HWND. `DcompOverlay=1` uses a composition chain with no HWND; `InitFromSwapChain` returns `-18`, and the process dies about 9 ms later. `DcompOverlay=0` gives an independent flip chain and is also the VRR / G-Sync path.
- **Measured:** PBZ 5×, 12,544 presents (the game's own chain: 2,535; PresentMon 4.95×), interval p50 6.068 ms, 14,336 provider calls, 0 warnings / 0 errors, `framesPresented=5`.
- **Not solved / not measured:** 4×/40 fps high-load switching drops frames (100% Present budget); 5×/30 fps has headroom. 6× is built but untested (KCD2 caps at 30 fps → 180 > 165 Hz). Do not promise "smooth in every scenario".

### Vectors, depth, the game's own FG, depth carry

- **Vectors:** provider label `[R139b] src=ngx`; `[R78]` refills five fields; merge/keep rules; `scale=(1.000,1.000)`, ~45% carried, `bound-fresh + bound-keep = bound`.
- **Depth:** `same_family` accepts the 4-byte plane inside DXGI 19/20/21 8-byte depth+stencil; `DepthFunnel`/`DepthFollowContract` four-layer net; `[R376b]` splits refusals by door; `[R376] copied 962/1200`, `[R63] 100%`, `[R801] decisions=1200`.
- **Game's own FG:** `SignalAt=3` conditional door — game FG active → effects-time, inactive → finish_present; `[R141o]` declares it, `game_fg_active=1`; `StopReset`.
- **DF-11 depth carry:** `DepthCarry=1` creates/releases `tex_depth_keep`; `[R809c] kept/used/stale`, `[R811b] src=carried`. Previously the door existed but the resource was never created — the mechanism was dead; this branch wires it.
- **Depth-lane fixes:** the lane format follows the tap (not the declared depth+stencil format), the tag uses the min common sub-region of depth/mvec, and a source smaller than the lane is accepted; the one-day `XeFGGuideCrop`/`DepthCapacity` keys are gone.

### Window, panel, live rate

- **Window / mouse / foreground:** Magpie hit-through layered window (`WS_EX_LAYERED | NOREDIRECTIONBITMAP | NOACTIVATE | TOOLWINDOW | TRANSPARENT`); `DispHitThrough=1` by default; `DispFollow`; `Ctrl+Alt+F6` peek; `[FG1]` gives the foreground back after showing.
- **Panel / HUD / T5:** six panel replacements for the 0.6.0 port; `[R330] 73 row(s)` with zero unknown IDs; T5 down from 10,804 per run to 23; `FgHud` frame-rate HUD outside the render path.
- **Live rate / on-off:** FG on/off hot switch (no new chain, no re-arm); 2x–6x hot switch; `[GROW]`/`[SHRINK]` allocate intermediates and release VRAM on downgrade, `[R341]` prints the MB delta.
- **The two faces of `DcompOverlay`:** `=0` gives an independent flip chain / VRR but keeps a bridge window; `=1` has no bridge window, but XeSS-FG cannot hand over (`-18` crash). Use 0 for FG.

### R301 adapter selection

A cloned display adapter reports `FFFFFFFF:FFFF:FFFF` as its PCI address. This branch uses the kernel PCI address from `D3DKMT_ADAPTERADDRESS` to distinguish a real GPU from a clone instead of the old "output count" heuristic. A virtual display no longer makes T2 refuse to arm; pure policy + a 162-line unit test + real-machine verification. See [`docs/R301_ADAPTER_SELECTION.md`](docs/R301_ADAPTER_SELECTION.md).

### FgCutReset and HWS diagnostic

- `FgCutReset=1`: the title's own `Reset` (cut, teleport, resolution change) is merged into `DLSSG.Reset` on a **rising edge**, one reset per edge; default off; `[R341]` prints how many were sent.
- `[R341] HWS`: reads `HwSchMode` and prints ON/OFF. DLSS-G's guide requires HWS; this is read-only diagnostics, it does not change the OS setting.

### HDR in this build

0.6.0 only "followed the game's HDR". This branch fixes the `fmt10` readback/pitch, adds the scRGB colour bridge and auto keys, the white-point slider, and the optional KCD2 HDR10 quirk. The full matrix is above; the technical note is [`docs/HDR_20261205_ZH.md`](docs/HDR_20261205_ZH.md) (Chinese).

---

## Install

1. Use an **add-on-enabled** ReShade (add-on API 20). This project does not ship ReShade.
2. Put `nvngx.dll_mgpu_bridge.addon64` next to the game's `.exe` (same folder as ReShade's `dxgi.dll`).
3. Put `mgpu.ini` and `panel_simple.txt` there too.
4. The `mgpu\` folder needs `nvngx_dlssnr.dll`, `libxess_fg.dll`, `libxell.dll`. These runtimes have their own licenses and are **not redistributed** by this repo/release; use your existing install or the official SDK.
5. Start the game and confirm `[MGPU][R141]` and `[MGPU][R141n]` in `ReShade.log`.

**This build does not modify game files.** The one exception is the optional KCD2 `Kcd2Hdr10=1`: it changes one byte in memory, defaults to off, and is restored by a restart.

### Minimal `mgpu.ini`

```ini
; ---- scRGB linear HDR ----
NrHdrScrgb=auto        ; absent/auto: on for fmt10, off for fmt24/28
NrHdrWhiteNits=203     ; BT.2408 reference white; 80 = scene/1.0 (diagnostic)

; ---- XeSS-FG (only if you want frame generation) ----
XeFG=1
XeFGHandover=1
XeFGGen=1
XeFGUnlock=3
XeFGMaxInterp=5        ; baked ceiling: the panel can switch up to 6x
XeFGFrames=1           ; current step: 1 = 2x (conservative; hot-switchable)
DcompOverlay=0         ; required for XeSS-FG; =1 crashes with -18
XeFGSceneThreshold=0.7
XeFGGapResetMs=100

; ---- format gate / KCD2 ----
XeFgFormatGate=auto    ; fmt10: do not hand over (1x); fmt24/28: normal
Kcd2Hdr10=0            ; only KCD2 HDR10 + XeSS-FG: set 1
```

`NrHdrScrgb` / `XeFgFormatGate` absent also means `auto`; `0` is an explicit off. Old 0.6.0 ini files upgrade without changes. **Never combine `DcompOverlay=1` with `XeFG=1`:** XeSS-FG needs a real HWND; the composition chain has none, `InitFromSwapChain` returns `-18`, and the process dies about 9 ms later.

---

## Usage / troubleshooting

| Log line | Meaning |
|---|---|
| `[MGPU][R141n] DISK IDENTITY: <bytes> …` | the add-on actually loaded; check this first |
| `[MGPU][P9.0] … dxgi=10/24/28` | game output: 10=scRGB, 24=HDR10, 28=SDR |
| `[MGPU][R139b] src=ngx` / `[R78] scale=(1.000,1.000)` | vector lane is using the game's declared vectors |
| `[MGPU][R376] … copied …` / `[R376b] depth refusals by door` | depth-lane copies / per-door refusals |
| `[MGPU][R809c] DEPTH CARRY` | DF-11 depth carry active (kept/used/stale) |
| `[MGPU][R141o] SignalAt=3 CONDITIONAL` | the game's own FG conditional door |
| `[MGPU][NRHDR] COLOUR BRIDGE ON … (NrHdrScrgb=auto)` | scRGB colour bridge active |
| `[MGPU][NRHDR] auto: format 24 … off` | fmt24 needs no bridge; auto off (normal) |
| `[MGPU][XFG] GATE 5/5 …` | XeSS-FG adapter/library/pipelines passed |
| `[MGPU][XFG] format 10 … handover NOT armed (XeFgFormatGate=auto)` | fmt10 + XeSS-FG safely refused; 1×, no crash |
| `[MGPU][XFG][HO] HANDOVER LIVE … fmt 24` | XeSS-FG took over on the HDR10 chain |
| `[MGPU][KCD2HDR] HDR10 quirk APPLIED` | the KCD2 one-byte quirk hit |
| `[MGPU][KCD2HDR] … not the expected build / 175-byte callback does not match` | KCD2 build mismatch; the game was left alone |
| `[MGPU][HDRD] RECORDING FAILED …` | FP16 readback/pitch problem; should not appear in this build |

**XeSS-FG first checks:** are `[XFG] GATE 1/5 … 5/5` all present; is `DcompOverlay=0`; does `[XFG][HO] HANDOVER LIVE` appear; `-18` / `0x24` is the composition-chain-no-HWND signature. **For scRGB games wanting FG:** check `[P9.0] dxgi=`. If it is 10 and the game has no HDR10 path, do not expect FG; `XeFgFormatGate=auto` only guarantees no crash and 1×. Do not patch `libxess_fg.dll`'s format check.

---

## Build

Windows, CMake and Visual Studio (MSVC, x64). ReShade headers are pinned by the build scripts through `VENDOR_LOCK.md`; Intel XeSS-FG SDK headers cannot be committed and must be placed in `third_party/xess_fg/`.

```powershell
cmake -S . -B build -G "Visual Studio 18 2026" -A x64
cmake --build build --config Release --target mgpu_bridge
ctest --test-dir build -C Release   # 9/9
```

Output: `build/mgpu_bridge.addon64`. Tested build identity:

```text
2,001,408 bytes
SHA-256 BFB917AF00E567FFA3BF5B4E247ED1797450C52D479018DF32FF93F57C11EC52
2026-12-27 17:16:13
```

`build/`, `ext/` and `third_party/xess_fg/*.h` are not committed (see `.gitignore`).

---

## Known limitations

- **Feeder quality is below native** (vectors/depth are estimated) and frame-generation jelly is more visible; **use 2x frame generation for Feeder titles** (`XeFGFrames=1`).
- **BO3 at 4K is a known performance problem**: the Feeder chain works; the 17:20 BFB917AF run climbed from R87 24.84% to 92.78%@4502 (cumulative, still rising; last 300 frames ≈97.3%), DMA 9.60–9.99 ms; 17:14 A7AC after re-arm was 98.07–98.08%; 04:32 same-generation 99.85%. Alignment drop under 4K heavy load is unresolved — start at 2x.
- **GTA6 LMB / vodka frame-cap reminder**: when using bridge frame generation, **do not use the launcher's built-in frame limiter — best with no cap at all** (LMB: `lmb.toml [display] frame_rate=0`). The vodka edition passed on the old build; **the updated architecture has not been tested on vodka**; back up first.
- **Tested this release**: only these six titles. On the final BFB917AF build only RE4 and BO3 have run so far; CP2077/FF7/Sekiro/GTA6 (LMB) are updated to BFB917AF + feed preset and pending a re-run; vodka untested.
- **HDR + XeSS-FG is HDR10-only.** This is the DLSS/XeSS developer-guide format contract, not a gate choice in this project.
- **scRGB linear HDR guarantees NR only.** For FG, find the game's own HDR10 path or give up HDR.
- KCD2's `Kcd2Hdr10=1` is valid only for `WHGame.dll` `0x6A350E20 / 0x05B2D000` with the matching 175-byte callback; a game update can invalidate it (it skips safely, it never hard-patches).
- The colour bridge only runs on the NRS path (`NRScale < 1`); the `NRScale=1` `nr16` path is not bridged.
- **XeSS-FG requires `DcompOverlay=0`.** `DcompOverlay=1` has no HWND; `InitFromSwapChain` returns `-18` and the process dies about 9 ms later. Exclusive fullscreen is not supported; use borderless.
- **6x is built but untested** (KCD2 caps at 30 fps; 30×6=180 > 165 Hz). `XeFGMaxInterp=5` is the baked ceiling; the panel switches 2x–6x.
- **4x/40 fps high-load switching drops frames.** It is a Present-budget problem (100% duty cycle), unsolved; 5x/30 fps has headroom. Do not market it as "smooth everywhere".
- The vector/depth lanes were measured on this round's six titles; other titles need their own `[R63]`/`[R376]`/`[R78]` checks.
- `DepthTransport=3` needs the game's own DLSS table; RE4 has no DLSS, so it uses `DepthTransport=1` (output size).
- `FgCutReset` defaults to off; it only merges a title-declared Reset, it does not change the frame-number gap rule.
- R301 only handles cloned display adapters; a different GPU/driver still needs a fresh adapter check.
- HDR was tested only on KCD2 (SDR / scRGB / HDR10) and RE4 (HDR10).
- Research/experimental code, no commercial support; evaluate anti-cheat/online-game risk yourself.

---

## Docs, release, credits

- Full Chinese README: [`README.md`](README.md)
- Changelog: [`CHANGELOG.md`](CHANGELOG.md)
- This release in plain language: [`docs/UPDATE_20261227_EN.md`](docs/UPDATE_20261227_EN.md) (Chinese: [`docs/UPDATE_20261227_ZH.md`](docs/UPDATE_20261227_ZH.md))
- HDR technical note (Chinese): [`docs/HDR_20261205_ZH.md`](docs/HDR_20261205_ZH.md)
- Depth-lane plan/ledger: [`docs/20261202_depth_lane_PLAN_ZH.md`](docs/20261202_depth_lane_PLAN_ZH.md), [`docs/20261202_depth_lane_LEDGER_ZH.md`](docs/20261202_depth_lane_LEDGER_ZH.md)
- R301 adapter selection: [`docs/R301_ADAPTER_SELECTION.md`](docs/R301_ADAPTER_SELECTION.md)
- Player key table: [`docs/CONTRIBUTED_KEYS.md`](docs/CONTRIBUTED_KEYS.md)
- Release: <https://github.com/NO1950/Neural-coprocessor/releases>

**Credits:** original project and 0.6.0 code by **Marcelo Guibout** (`maohgad-web/Neural-coprocessor`, MIT). XeSS-FG five-site unlock table referenced from Coldwood1026 / OptiScaler; DLSS-NR HDR colour bridge and HDR10 format boundary referenced from OptiScaler's DLSS-NR HDR work and the KCD2 HDR10 quirk (see `THIRD_PARTY.md` and source comments). This branch's vector/depth lanes, window/panel, XeSS-FG, HDR fixes, KCD2 quirk and Chinese/English docs: **NO1950**. Not affiliated with NVIDIA or Intel; DLSS and XeSS are trademarks of their owners.

MIT License, see [`LICENSE`](LICENSE).
