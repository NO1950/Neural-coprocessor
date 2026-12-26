# Feeder synthetic guide provider (DX11 first slice, 2026-12-24)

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
* The provider refuses to publish once any native guide owner/contract
  (src 1..5) has been seen (including the rejected publisher recorded when a
  Feeder-first epoch is lost to native), or when the owner ledger is bound to
  another source. It does not implement an after-the-fact automatic yield.
* Feeder's D3D12 carriers must be directly shareable RG16F. If that share is
  unavailable the vector half is absent for the session; the game-vector
  conversion carrier is not used for synthetic guides.
* The table declares the same-frame colour (`KEY_COLOR`), depth and MV carriers;
  NR consumes the raw half of the per-frame `xfg_guide_record`, and XeFG reads
  the same record's finalized half populated from seal v4. The optional NR
  jitter/mvscale/reset inputs remain on the existing live-calibrator path; they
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
  `[R811b] zero=0.0%`, `[R244] REVERSED-Z agrees`.
- On DX11, the game's ReShade runtime is D3D11 while the bridge runtime is
  D3D12. `dllmain.cpp` now maps the D3D11 runtime to `g_rt_game` so the R158
  overlay mirror opens Home's overlay on the bridge runtime too (previously
  `[MP3] ... on the neither runtime`, no `[R160]`, panel only after F6).
- XeFG handover can only arm inside the first `present_resize` (one-shot per
  stream). Turning `XeFG=1` on live and pressing End OFF/ON re-runs the gate
  but not the resize: `GATE PASSED` with no `[XFG][HO]` handover and no
  framesPresented. Put `XeFG=1`, `XeFGHandover=1`, `XeFGGen=1` in `mgpu.ini`
  **before launch** and restart the game. `XeFGFrames=1` is 2x.
