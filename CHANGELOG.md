# Changelog

> `pr/060-xess-fg` 相对 0.6.0 的完整差异（XeSS-FG、向量/深度通道、窗口/面板、R301、FgCutReset、HDR、FSR2→DLSS、REFramework 整合）见 README 的“我们和 0.6.0 的差别（完整版）”。

## 2026-12-27 17:16 — Feeder 统一生命周期（BFB917AF）：一份 feed preset，光流自动开关

> 用户向说明：[docs/UPDATE_20261227_ZH.md](docs/UPDATE_20261227_ZH.md)（英文：[docs/UPDATE_20261227_EN.md](docs/UPDATE_20261227_EN.md)） · Release：`feeder-dx11-20261227`

**构建**：`BFB917AF00E567FFA3BF5B4E247ED1797450C52D479018DF32FF93F57C11EC52` / **2,001,408 B** / 2026-12-27 17:16:13（MSBuild Release x64，ctest 9/9）。

### 一句话

Feeder 不再拆成“ReShade 光流 shader + addon provider”两截各自控制：`Feeder=1` 现在是一个完整生命周期，addon 按“原生 owner / arm 状态”自动开关 `DLSS5_Feed.fx`；**只需一份 feed preset**，空 / DepthTap preset 退役；原生游戏、菜单、OFF 都不再白跑 84-pass 光流。

### 改动（5 文件 +79 行）

- `src/gpu1_context.hpp/.cpp`：新增 `stream_arm_active_for_feeder()`（requested/armed 且非 OFF 排空/已结束）。
- `src/feeder_provider.hpp/.cpp`：新增 `reconcile_technique(effect_runtime)`：`want = Feeder=1 && arm_window && !is_native_owner_or_contract()`；逐帧对照 `get_technique_state`，用 ReShade `set_technique_state` 自动开/关；日志 `[MGPU][FEEDER] DLSS5_Feed technique auto-ON/OFF: Feeder=1, arm_window=…, native_owner=…`。`prepare_d3d11/d3d12` 在 native 或非 arm 窗口静默返回，不误报 gate 拒。
- `src/dllmain.cpp`：DX11 GAME runtime 与 DX12 GAME runtime（`rt_is_game = true` 后）各调用一次 `reconcile_technique(runtime)`。
- 规则：原生 owner/契约出现 → OFF；桥 OFF / 未 arm / 排空中 / 已结束 → OFF；`Feeder=0` → OFF；只有 `Feeder=1` + arm 窗口 + 无原生 owner → ON。bridge runtime 不参与（`gpu1.ini` 仍空）。

### 最终构建实跑（2026-12-27 17:19–17:22）

| 游戏 | 结果 |
|---|---|
| **RE4** | **过**：feed preset 自动 OFF（`native_owner=1`；无 auto-ON、无 `guides READY`）；`DECLARED-ONLY ARM`（2560×1440 fmt=41）；R87 98.63%@301 / 99.16%@601；XFG 5x；`ERROR=0` |
| **BO3** | **链路过**：启动 auto-OFF → End auto-ON → `guides READY`、owner=feeder、`CONSUMER READY owner_src=8`；R87 24.84→92.78%@4502（累计仍在上升，末 300 帧约 97.3%）；DMA 9.60–9.99ms；XFG 3x；`ERROR=0`。4K 重负载坏窗风险仍在；17:14 A7AC 重绑后 98.07–98.08%，04:32 99.85% |

### 部署 / 文档

- 六款全部更新：addon = **BFB917AF**、preset = 唯一 feed preset（`5D2BA814…`，RE4 运行后 ReShade 追加了 mgpu_depth_tap 预处理段，`Techniques` 仍只有 Feed）、INIs 保持各自通用版（RE4 `ED1880E2` XeFGFrames=4；BO3 `6BFBFB71` XeFGFrames=2；CP/FF7/LMB `E928D2C7`；Sekiro `15A73A68`）。备份 `00_backups/20261227_1716_before_feeder_unify_test/`、`00_backups/20261227_1730_before_feeder_unify_deploy/`。
- 包：`MGPU_Bridge_pack_20261227_{full,lite}` 改为 BFB917AF + 唯一 feed preset + 新 README/KEYS/check/deploy/UPDATE/源码；`docs/FEEDER_PROVIDER.md`、README 两语言、UPDATE 两语言、`assets/mgpu.ini` 同步。
- 测试口径：BFB917AF 上仅 RE4、BO3 已跑；CP2077/FF7/只狼/GTA6 LMB 已更新待复跑；vodka 未测。

## 2026-12-27 — Feeder 兜底、一份通用 INI、声明深度 ARM 与大扫除

> 用户向说明：[docs/UPDATE_20261227_ZH.md](docs/UPDATE_20261227_ZH.md)（英文：[docs/UPDATE_20261227_EN.md](docs/UPDATE_20261227_EN.md)） · Release：`feeder-dx11-20261227`

### 一句话

这一版让 MGPU Bridge 不再只服务“自带 DLSS / FSR 的游戏”：新增 **Feeder 兜底提供者**，没有原生超分的老游戏（BO3、只狼实测）也能用双卡 DLSS 神经渲染与帧生成；同时把配置收成**一份通用 INI**（157 键、`Feeder=1`、NGX/FFX/FSR2 钩子全开、dead=0），加入**声明深度 ARM** 与 **FSR2 门控**，并删除旧 Calib / census / tap 学习 / 旧探针等一大批代码。

**构建**：`A7AC6B87E2CA83EF392A19C6F970078242A641DEB465B4A0E2D48B799299C81E` / **1,999,872 B** / 2026-12-27 14:30:06（MSBuild Release x64，ctest 9/9）

### 新增 / 改动

- **Feeder 兜底提供者**（`src/feeder_provider.cpp/.hpp`、`src/feeder_observe.cpp/.hpp`、`assets/reshade-shaders/Shaders/DLSS5_Feed.fx`；说明 `docs/FEEDER_PROVIDER.md`）：新增 `SRC_FEEDER=8`；用 `DLSS5_Feed.fx` 的 `DLSS5_MV` / `DLSS5_Depth` 作为 guides，走现有 carrier → 声明表 → `depthsrc` / `stream_mvec_copy` → Seal/GuideRecord 路径；DX11 先行、DX12 后端后补；不加新队列/新消费者。
- **原生优先与每次 arm 重置**：`is_native_owner_or_contract()` 见到原生 owner/契约即不绑定/不发布；`sync_arm_scope()` 每次 End 新 arm 重置 veto 与本地状态；`refused_reason` 区分缺 technique / 缺 guide / 尺寸不符；FeederObserve 只读仪表默认关。
- **声明深度 ARM**（`gpu1_context.cpp`）：`depth_handle==0` 时若 owner 已 bound、table 有有效声明深度、声明 desc 有效，则用声明 desc 给 lane 定尺寸并继续 arm；contract 路线仍不走 tap 拷贝。空 preset / 无光流也能启动。
- **FSR2 anchor 门控（D62E）**（`fsr2_core.cpp`）：`anchor_hot_allowed()` 在首个属于 FSR2 profile 的 pass 初始化前全部 early-return；`g_profile_pass_seen` 只在 profile pass 命中时置位（`[R381k] profile pass initialized - FSR2 anchor hot path ARMED`）；非 FSR2 游戏只保留注册、一次性 pipeline hash 与至多 256 条 `R381g`。
- **一份通用 INI**：`assets/mgpu.ini` = 157 键（`Feeder=1`、`NgxHook=1`、`FfxHook/FfxBackend/FfxDlssMask/FfxFsr2Hook/FfxPassProbe/FfxSlotProbe=1`、`DepthSource/DepthContract/MvecFromEval/MVecContract/DepthCarry/DepthFunnel=1`、`MVecBarrierSource=2`、`StageCopy=1`、`DX11=1`、`CopyQueue=2`、`XeFG=1`、`FgBackend=3`、`NRPreset1/2=1`、`SignalAt=3`、`ArmMode=manual` 等），无死键；默认 `XeFGFrames=1`（2x）、`NRScale=0.75`、`StructureStrength=1.0`。
- **清理**：老 Calib 校准器退役（IAT 改写、指针扫描、私有副本探针、`TraceNvapi` 删除），只保留 `NgxHook=1` 内联表捕获；删除 `mvec_census*`、`mvec_extract*`、`mvec_funnel.hpp`、`mvec_sel.hpp`、`tex_census*`、旧 tap 学习/普查、R280、`reference/mgpuPERFORMANCE.ini`、`reference/mgpuQUALITY.ini` 等；活动 INI 死键清空。
- **LMB（GTA6）专项**：深度 consumer RowPitch 按源行距适配；NR guide 分辨率匹配（`NRGuideMatch=1`）；最终根因是 LMB 自带锁帧（`lmb.toml` `frame_rate=30`）→ `frame_rate=0` 后正常。**LMB / vodka 用户用桥的帧生成时不要用启动器自带锁帧，最好完全不锁帧。**
- **End / 重绑**：`CreateFeature` 等待条件修复（不再把提前唤醒当完成）；`xess_fg` 重新读新配置；arm-scoped Feeder；`SignalAt=3` 等并入。
- **规模**：相对 12-24（`fbc3e42`）60+ 文件，约 +8.5k / −16.0k 行（净删约 7,100 行）；构建 2,254,336 → 1,999,872 B（−11.3%）。

### 已验证（本轮实跑）

| 构建 / 配置 | 游戏 | 结果 |
|---|---|---|
| A7AC，空 preset、Feeder=0 | CP2077 / NGX | `[R63] DECLARED-ONLY ARM` → `CONSUMER READY`；R87 98.63%@301 / 97.51%@1201 / 98.36%@1801；DMA 4.39ms；XFG 4x |
| A7AC，通用 INI + depthtap | RE4 / FSR2→DLSS | R87 98.99%@301 / 99.16%@601；`ARMED` + `R381o REPLACE`；XFG 5x |
| A7AC，通用 INI + feed preset | 只狼 / Feeder(DX11) | owner=8；R87 92.78→99.41%@4801 / 99.31%@5101 / 99.22%@5401；DMA 6.66ms；2x；`hot-path gate ON` 无 `ARMED` |
| A7AC，16:05 清理版 INI | BO3 / Feeder(DX11) | 链路通（owner=8、guides、R63/R78）；4K 动作局仍坏窗：R87 62.84→73.21%、DMA 9.32ms（已知问题未解）；早段 04:32 同代构建 99.85% |
| A7AC，16:05 清理版 INI | FF7 Rebirth / FSR(FFX)→DLSS | R87 79.01%@902 → 92.31%@2102；DMA 6.30ms；XFG 5x |
| 12-25 / 12-27 早段多颗构建 | GTA6（LMB 版）/ NGX | 12-25 长跑 64 分钟；09:20/10:02 R87 99.87/99.92%；取消 LMB 锁帧后正常；最终 A7AC 仅启动未 arm |
| 12-24 Feeder-only 测试局（1FE056 等） | FF7 Rebirth / RE4 / DX12 Feeder | 两局跑通（R87 91.12% / 98.65%）；用户反馈 Feeder 向量/深度质量低于原生，老游戏建议 2x |

### 边界 / 已知问题

- **占用率安全线（重要）**：**游戏渲染卡（GPU0）建议 ≤ 90%**（锁帧/限帧或降低画质留余量）；GPU0 跑满时 Feeder 光流会把原始帧拖到约 50%，帧生成效果明显变差。**神经卡（GPU1）建议 80%–90%**，不要顶满 100%；否则 NR 与帧生成可能挤在同一个源帧间隔内算不完，偶发掉帧/卡顿。GTA6 LMB/vodka 不要用启动器自带锁帧，用其它方式留 GPU0 余量。
- **Feeder 画质**低于原生，帧生成果冻感更明显；**用 Feeder 的老游戏建议只开 2x**。
- **BO3 4K**：DMA ~9.3ms、动作激烈时 R87 掉到 62–73% 是已知问题，本版未解决；建议 2x / 降低负载。
- **GTA6 vodka 版**：旧版跑通过；更新后的架构未在 vodka 上实测（clean-060 曾在 vodka 出现 End 后 device hang，已回滚旧稳定版）。
- 通用 INI 铺开后（16:20）只有 RE4、只狼完成实跑；CP 的 Feeder=1 + 空 preset 组合、BO3/FF7 的通用版重跑未做；LMB 最终 A7AC 仅启动检查。
- 其余边界沿用 12-24：online/反作弊自评估；仅 render-side；app swapchain 重建不在范围；无契约 TAA 需显式 legacy 等。

### 包

- `MGPU_Bridge_pack_20261227_full.zip`（全量，含运行库）/ `MGPU_Bridge_pack_20261227_lite.zip`（轻量，不含大件运行库）；包内 `presets\` 提供六款实测 preset；默认 `game_root\ReShadePreset.ini` = 空 preset。
- 源码 tag：`feeder-dx11-20261227`；包内 `source\bridge\` 有完整源码 zip + 相对 12-24 的补丁。

## 2026-12-24 — 手动 End arm；游戏内热改超分挡位无需重启（clean-060）

> 用户向说明：[docs/UPDATE_20261224_ZH.md](docs/UPDATE_20261224_ZH.md) · Release：`manual-arm-20261224`

### 一句话

默认 **手动 End arm**：启动 OFF/原生画面，进 gameplay 按 End 才 fresh arm；之后在游戏内改 DLSS/FSR 超分挡位或 RT，按 **End OFF→ON** 在新 owner/几何上重建即可，**不需要重启游戏**。严格契约路线不再用时钟猜 no-contract。

**构建**：`2,254,336 B / B7AAB360DC541F000466E8B9F8200C3A70883270A06A8EF24397FD8974809D52 / 2026-12-24 06:49:42`

### 架构翻新全貌（不是单一手动 arm）

- **选卡**：从输出/显示器/名称/偏好改为游戏真实 D3D 渲染设备 LUID + 物理身份；R=真实渲染卡（厂商不限）、N=另一张可承载当前 NR 后端的实体 NVIDIA；可选 `mgpu.selection.ini` BDF 覆盖；88 项测试，CP2077 自动/手动两局通过。
- **契约 owner / 单写者**：每 stream/epoch 一个 accepted owner；owner/instance/geometry 变化 → `EPOCH LOST`、不自动换源、不落 tap/census/carry；严格 depth/MV 同帧成对完整，缺一即整对 withheld；`R103` pending/lost 清 override；owner lost tombstone、晚到 contract 拒绝、request-time epoch；RE provider B 路让位、RE Scene `src=5` 纳入 owner、RE4/A3 second view 守卫。
- **同帧账 / Seal v4**：单运输记录带 owner/epoch/commit/pair + colour/depth/MV + 可选 jitter/mvscale/camera；`OWNER FRAME complete/reason/pair`；`R63`/`R78`/`R139b` 对账；删旧 XeFG staging/seqlock/pipe snapshot 重复视图；`R825` freshness、`R188` churn、`R486d` 标签、A0/A1 FIELD TRACE。
- **单 GuideRecord**：NR 读 raw 半（与 XeFG 是否启用无关），XeFG 读下一 poll finalize 的半；NR 不再读本地 slot flags；可选 jitter/mvscale/reset 仍 live（边界）。
- **Pipe=2 / guide 生命周期**：保留 Pipe=2；Pipe=2+XFG 时取消 CopyQueue f+1 lookahead（当前帧 CQ unpack 保留），避免 tag 前覆盖 guide 双缓冲；`[GUIDE][LIFE]`。
- **arm / 无契约**：手动 End OFF/ON、无时钟 fresh arm、NGX session 复用/feature 重建、XFG pause/resume、`handle_set` rolling32、external 与 panel 请求分源；严格路径删除 240 pending/STABLE_NEED/DepthHold/MVecHold 自动转换；无契约只由显式 legacy 配置选择。
- **多契约 WIP**：LUMA/TAA 当前只读识别（`LumaId=1`；`TaaProfile=re2` A2 仅识别/不发布），不是 owner；DX11/mvec census/camera 检查为无契约调查基础；CP2077 自带 FSR2.1/TAA 不在 FFX 钩子且默认 `MVecTap=0`；TAA 需显式 legacy。

### 新增 / 改动

- **手动 OFF/ON + 无时钟 fresh arm**（`ArmMode` 默认 manual，`ArmKey` 默认 End）：启动/OFF 用 F6 peek 隐藏桥窗/取消 root 露出原生游戏；End ON 走无超时 fresh arm（等首个 declared owner/depth/MVec）；End OFF 排空→`stream_release(true)` 释放 arm-scoped 资源但保留 device/present/XFG handover；ON 复用进程级 NGX session、销毁旧 neural params、按新几何重建 features/transport；XFG 在第一张新 guide present 重新 enable。`ArmMode=auto` 才走 AutoArm/外部通知 fallback；现 `AutoArm=1` 在 manual 下忽略。覆盖 render-side 变化（输出 swapchain 不变），不覆盖 app swapchain 重建。
- **契约 owner / guide 账本**：`DepthContract=1` 或 `DepthSource=1/4` 下每 stream/epoch 只绑定一个 depth+MV owner（同 owner/epoch/instance/geometry 的 accepted table 才有效）；depth/MV 必须同帧成对完整；缺失/拷贝失败/尺寸拒绝/句柄不属 owner 时整对 withheld，不再逐字段回退 tap/census/carry；owner/instance/geometry 变化 → `EPOCH LOST`，只有显式新 epoch 可重绑。删除严格路径的 `240 pending→no-contract`、`STABLE_NEED=240`、`DepthHoldMax` 自动无 depth、`MVecHold*` synthetic 降级；无契约路线仅由显式 legacy 配置选择，`pending` 永不自动锁 no-contract。`MVecHold*`/synthetic 降级只在显式 legacy/no-contract 路径保留。
- **外部场景通知与操作员 arm 分源**：新增 `ui_request_panel_arm()` / `ui_take_panel_arm_request()`；面板 START NOW 走独立请求，REFramework `mgpu_re_arm_now()` 仍走 `ui_request_arm()`；manual 下忽略 external 并打一次说明日志，只有 auto 接受。新增 external 来源日志。修复 RE4 菜单几何自动 arm → 入场 `EPOCH LOST` / 初始闪。
- **CP2077 菜单 handle churn**：`handle_set` 由 append-only 上限改为 **rolling recent window 32**（满则淘汰最旧、新 handle 必入窗；当前 fresh 表 handle 先 add 后 contains；内存固定、切换次数不限；滑出窗口的旧 handle 仍拒绝）。修复反复开关菜单后 `depth-handle-not-owned` 持续 withheld：C44C 11 条 → 6F22(cap256) 0 条（R188=112）→ B7AA(rolling32) 0 条（60+ 次菜单、R188=164），无闪烁、FG 正常。
- **其它**：单 owner RE provider 约束；adapter selection 接口/测试（88 checks）；NR 与 XeFG 共用 `GuideRecord`；`Pipe=2` 取消 f+1 CQ lookahead 的 guide lifetime 修复；`R188` depth source churn 观测；`R486d` 消费等。

### 已验证（按构建）

| 构建 | 游戏 / 路径 | 结果 |
|---|---|---|
| B7AA | CP2077 / NGX | 手动 End + 60+ 次菜单：`depth-handle-not-owned=0`、`ERROR=0`、`EPOCH LOST=0`、`R188=164`、`tags=2401 fails=0`；无闪烁、FG 正常 |
| B7AA | FF7 Rebirth / FSR(FFX)→DLSS(NGX) | 手动 End 多轮；owner=ffx/ngx 的 `OWNER FRAME complete=yes`；用户无可见回归（旧有 f=2,3 BAD MAGIC 两条） |
| 6F22 | CP2077 / NGX | `depth-handle-not-owned=0`、`ERROR=0`、`R188=112`；无闪烁、FG 正常 |
| 5892 | RE4 / FSR2→DLSS | 4 次 End OFF/ON、5 arm、NGX reuse、10 CreateFeature、4 DestroyParameters、5 XFG enable；末段 complete/both、tags=4201 fails=0 |

### 包

- `MGPU_Bridge_pack_20261224_full.zip`（全量）；`MGPU_Bridge_pack_20261224_lite.zip`（轻量）。
- 默认 `mgpu.ini` / `panel_simple.txt` = RE4 实测部署（62,229 B / `FBD4EE1A…028B2`；7,433 B / `B42E8471…19809`；33 控件行全注册 + 33 `ui.*` 标签）；全量含 REFramework/ReShade/DLSS/XeSS 库与 runtime，轻量只含我们改的件 + 默认配置 + depth tap + 文档/源码。

### 边界

- 默认需要手动 End；标题/读盘/菜单阶段按 End 会 arm 到临时几何；进 gameplay 后 End OFF→ON。
- 无契约 TAA 必须显式 legacy 配置；TAA A2/LUMA 当前只识别、不是契约 owner；`NoContractRoute=1` 未实现。
- CP2077 自带 FSR2.1/TAA 不在 FFX 钩子覆盖内、默认 `MVecTap=0`；用 DLSS 或显式 legacy/tap。
- 只保证 render-side 变化；app swapchain 重建不在范围内。`handle_set` rolling32 非次数预算。

## 2026-12-08（续）— FFX 路线的证据纪律（`fsr-evidence-20261208`）

### 一句话

不扩能力，只把 FFX（A 段）路线上的**量具与结论**变成有证据的：测试注入有界、create 期的尺寸上限真的被检查、调试视图被拒、镜头行可判读、写进 ini 的标题结论必须先见过一次契约、非 NVIDIA 渲染设备有一行能读懂的诊断。

### 新增

- **`FfxDescTestCount`**（测试键，默认 1）：`FfxDescTest=1` 现在只拒前 N 个 upscale 帧，之后照常发布。旧行为是整局拒绝（`dispatch=2276 published=0`），会把这一局伪装成"没有契约的标题"——12-07 23:30 的 ini 污染正是从这里开始的。
- **`debug-view=` 计数**与一次性行 `[R381] FSR DISPATCH DRAW_DEBUG_VIEW`：`ffxDispatchDescUpscale::flags` 的唯一已定义位 `FFX_UPSCALE_FLAG_DRAW_DEBUG_VIEW` 置位时，该帧不发布、不进车道、不喂相机。
- **`FSR LENS … DECLARED / NOW USABLE / CHANGED`** 三段式行 + `implies hFOV=` + 一次性 `FOV SUSPECT`：镜头 one-shot 不再能锁死首帧的退化值，`fovY=` 打生效值（配置兜底时另标标题原始值）。
- **`title_verdict_needs_a_contract()`**：`[R311e]` 与 `[R278]` 的"关掉向量"类写入必须先在本会话见过一次生产者发布契约，否则不写盘并打 `is NOT written (no contract was observed in this session)`。tap 自己的键（candidate/units/signs/正向 learned）豁免。
- **`[R381p] FfxBackend=1 ON A RENDER DEVICE THAT IS NOT NVIDIA`**：B 段首次开 DLSS 会话时读游戏设备厂商并警告一次（只诊断，不拒绝）。

### 修复

- **`[R381] UPSCALE CREATE` 的注释宣称了代码里不存在的检查**：`maxRenderSize`/`maxUpscaleSize` 此前只被打印，从未被守卫使用。现进 `desc_fields`，`render-exceeds-create` / `upscale-exceeds-create` 两条具名检查超上限即拒（低于上限合法，动态分辨率必须通过），离线测试逐条自证。
- **`[R311e]` 不再写 `MVecLearned=99`**：该键被 arm 路径读成"从 arm 起绑零场"（一个关于**标题**的断言），而 R311e 只测到了"我们自己的提取不是本作运动"。改写 `MVecTap=0 + MVecExtractOff=1`，并说明真无向量的标题用 `MVecHoldD3D12=` 收口。
- **`cam=lens(no view)`**：`cam=absent` 此前只表达"没有视图基"，于是"有镜头、没矩阵"的 FFX 相机在 feed 行上被写成 `proj=derived | cam=absent`。新增只读字段 `cam_lens`（guides → pipe 快照 → feed），只增值、无消费者分支。

### 实测

- 注入局（KCD2，01:18）：`desc-bad=1` 后 `published=81 → 1281`，`presents=600/1200 framesPresented=2 gen_enabled=1 genResult=0`；旧版同路线 `published=0 desc-bad=2276`。
- 正常局（KCD2，02:00，`A6806383`）：`desc-bad=0 | debug-view=0`、`[R309]/[R311e]/[R278]` 0 条、`[R280] MVEC EXTRACT armed` 0 条、`xfg_note_mvec=577 → 2377`、`presents=2400 framesPresented=2 gen_enabled=1 genResult=0`、`[R63] 2701/2701`、`DEVICE_HUNG 0`、非 N 卡警告 0 条（N 卡，正确沉默）。
- 镜头局（KCD2，01:29）：`fovY=1.2492 rad (71.57 deg) … implies hFOV=105.00 deg at aspect 1.808 | usable=yes`、`cam=lens(no view)`、无 `FOV SUSPECT`。
- 离线：`tests/ffx_desc_guard_test.cpp` → `RESULT: PASS (0 failures)`（12 个 id 全部有名字且互异）。

### 已知边界

调试视图标题、非 NVIDIA 渲染设备、首帧退化标题三者**没有实机样本**；R2 的注入验收局仍待跑；相机 fov 的垂直/水平语义只能靠"改游戏内 FOV 看 `FSR LENS CHANGED`"判定。详见 `docs/UPDATE_20261208_ZH.md`。

## 2026-12-08 — FSR 全系适用性（A1–A3）

### 一句话

FSR 4 与 FSR 3.1 **共用 FFX API 与同一个 432 字节 dispatch 布局**（编译 AMD v1.1.3 / v2.1.0 / v2.4.0 三个头核对），变的是**创建期版本协商**；所以适用性只取决于"走不走 FFX API"，与 FSR 大版本号无关。本轮把这条从"推断"变成"编译期 + 运行期双重自证"，并把描述符读错从静默变成点名失败。

### 新增

- **A1**：SDK 钉 `7539ae8b`（v2.4.0 / `FFX_UPSCALER_VERSION=4.1.2`）；新增 12 条 `static_assert`（dispatch 的 `exposure@168`、`enableSharpening@392`、`sharpness@396`、`frameTimeDelta@400`、`preExposure@404`、`cameraNear@412`、`cameraFar@416`、`cameraFov@420`、`flags@428`；create 的 `maxRenderSize@20`、`maxUpscaleSize@28`、`sizeof==48`；版本 desc `version@16` 与类型 `0x0001000B`）。启动行打印 `FFX_UPSCALER_VERSION` 与 `sizeof(resource)`（取自头文件，不再写字面 48）。
- **A2**：`ffxCreateContext` 钩子有界遍历 pNext（≤8 跳 / 16 B/跳 / SEH），识别 `0x0001000B` 并把 `version` 解成 `major.minor.patch`；三行一次性日志：`UPSCALER VERSION:`（含"标题没发版本 desc"的诚实缺席分支）、`version table:`、`UPSCALE CREATE:`（flags + 两个 max 尺寸 + backend desc 是否在链上）。首帧契约行末尾追加与 create 尺寸的对账结论。
- **A3**：`src/ffx_desc_guard.hpp`（新，纯头，纯函数）九条具名检查 + 注入项；`on_upscale` 在发布前调用，失败帧不发布契约、不喂向量/深度车道，游戏的 FSR 照画；每条检查一生一条 `[R381] UNKNOWN FSR DESCRIPTOR VERSION (… check=<名>)`；计数 `desc-bad=`。故障注入键 **`FfxDescTest=1`**。
- **`RESOURCE FORMATS` 行**：把描述符里的 `FfxApiSurfaceFormat` 与资源自身的 `DXGI_FORMAT` 同帧并列（本条是本轮抓到静默错读的产物）。
- `tests/ffx_desc_guard_test.cpp`：九条检查各构造一次失败、基线必须通过、AMD 格式名表钉住；不依赖游戏/D3D12。

### 修复

- **向量格式白名单用错了编号体系**：`FfxApiResourceDescription::format` 是 AMD 的 `FfxApiSurfaceFormat`（`ffxApiGetSurfaceFormatDX12` 映射而来），不是 DXGI。旧写法（DXGI 编号）既会拒绝真的 `R16G16_FLOAT`（AMD 叫 18、DXGI 叫 34），又会把 `R8G8B8A8_UNORM`（AMD 编号 10）当向量接受。已改为 AMD 编号 `{4, 6, 18}`，并在离线测试里把"旧编号必须被拒"写成断言。

### 实测（同一构建 `CB1E1ACC` / 2,148,352 B）

| 标题 | 读数 |
|---|---|
| KCD2（FFX API，正常局） | `UPSCALER VERSION: … sends no version descriptor … (1 pNext link)`、`UPSCALE CREATE: flags=0x9 maxRender=2560x1416 maxUpscale=3840x2124`、`dispatch=710 upscale=710 published=710 desc-bad=0`、`[R63] f=901 valid=902`、`[R78] copies=902`、`[XFG] framesPresented=2 genResult=0`、`DEVICE_HUNG 0` |
| KCD2（`FfxDescTest=1`） | 恰好 1 条 `check=injected`、`published=0`、`desc-bad=2276`、`[R63] 1801`、`[R78] copies=1802`、`[XFG] framesPresented=2 genResult=0`、`DEVICE_HUNG 0` |
| RE4（pass 链） | `[R381o] REPLACE accumulate #600`、`[R63] f=601 valid=601`、`[R78] copies=601 missing=0`、`[XFG] presents=600 framesPresented=5 genResult=0`、0 条 UNKNOWN |
| DI2（pass 链，legacy FSR2） | 只换二进制、ini 不动（`FfxBackend=0`）：`[R381] no FidelityFX API DLL is loaded yet`、`[R381f] HOOK LIVE via exe export`、`[R63] f=2701 valid=2701`、`[R78] copies=2548 missing=153`、`[R809c] kept=2542 stale=85`、`[XFG] presents=2400 framesPresented=5 genResult=0`、`DEVICE_HUNG 0` |

`DEVICE_HUNG: 0` 四局。DI2 的 `[R63]`/`[XFG]` 与 12-07 基线逐字相同，`[R78]` 略低（94.3% vs 97.4%，不同存档/场景，未归因）。

## 2026-12-07 — REFramework 整合（A 段识别者；RE Engine 全系）

### 一句话

**REFramework 编进游戏进程做 A 段识别**：每帧从 Scene render layer 发布 colour/depth/velocity（provider `src=5`，与 NGX/FFX/FSR2 并列），桥继续做 DLSS-NR 与 XeSS-FG。识别来自框架 SDK 而非每标题数据，**理论上支持所有 REFramework 适配的 RE Engine 游戏**；实测 RE2（纯 TAA）、RE4（FSR2）、KCD2（原生 DLSS + 24 位深度）、DI2（FSR2 2.2）。

### 修复

- **键盘被抢 / Alt+Tab 失效**：REFramework 的 `DInputHook` 对游戏键盘设备执行 `Unacquire → SetCooperativeLevel(FOREGROUND) → Acquire`；保留钩子、移除副作用，`WindowsMessageHook` 不再安装，ImGui 帧不再启动。
- **神经画面被游戏窗口盖住**：`DispFollow=0` 时桥窗口只在创建时 topmost 一次；公共键 `DispFollow=1`。
- **arm 时机**：桥的启发式（600 帧 + 3 s 静默）改为框架在第一帧 gameplay 调 `mgpu_re_arm_now()`。
- **`MVecScale` 符号**：`xess_fg.cpp` 去掉 `fabs`，声明值带符号透传（RE2 的 `-830.5` 不再被翻成正值）。
- **框架菜单退休**：启动即关（`MenuKey_V2=-1`），ReShade 面板只剩 `MGPU Bridge` 页签。
- **24 位深度**（`src/depth_fmt.hpp`）：按格式类建车道，声明 44/45 → 车道 **fmt 46**（44→46 位精确），不再退回 tap。

### 实测（同一构建 `520A1D3E` / 2,141,184 B / built 2026-12-07 01:01:39）

| 标题 | 读数 |
|---|---|
| RE2 | `[A3-PROBE] publish=1`、`[REP] publish=1 src=5`、`[P4.1] Success`、`[R63] mode=1` |
| RE4 | `[R63] f=4501 valid=4501`、`[R78] copies=4501 missing=0`、`[XFG] presents=4200 framesPresented=5 genResult=0` |
| DI2 | `[R63] f=2701 valid=2701`、`[R78] copies=2631 missing=70`、`[XFG] presents=2400 framesPresented=5 genResult=0` |
| KCD2 | `[R376d] lane class=UNORM24`、`[R63] f=1201 valid=1201`、`[R78] copies=1201 missing=0`、`[R809c] kept=1185 stale=0`、`[R811b] fmt=46 zero=0.0%`、`[XFG] presents=1200 framesPresented=2 genResult=0` |

四款均 `DEVICE_HUNG: 0`。

## 2026-12-05 — scRGB 线性 HDR 的 NR 颜色桥、XeSS-FG 自动门、KCD2 HDR10

### 一句话

**这次只证明：scRGB 线性 HDR（FP16，`dxgi=10`）的游戏能跑通 NR、画面正常、不崩。**
**如果要在这种格式的 HDR 游戏里同时开 HDR 和 XeSS 帧生成，scRGB 走不通；只有找游戏是否像 KCD2 一样内置了 HDR10 通道，或者在该游戏放弃 HDR。**

原因：DLSS Frame Generation 与 XeSS-FG 的开发者指南都明确，HDR 只支持 **HDR10 / `R10G10B10A2_UNORM` / BT.2100**，不支持 FP16 / scRGB。XeSS-FG 指南原文：

> *“XeSS-FG provides support for HDR displays with the `R10G10B10A2_UNORM` pixel format. … must be in HDR10 / BT.2100 color space.”*
>
> *“Please note that XeSS-FG does not support the FP16 HDR format and scRGB color space.”*

### 修复

- **FP16 读回 / pitch**：64×4 存活采样把 4 B/px 写死，`fmt10` 下读回缓冲 1024 B、`RowPitch=256`，每帧 `Close` 返回 `0x80070057`，整局无帧。改为按 `bpp_of(fmt)` 计算（`64 × bpp`）。
- **scRGB 颜色桥**：NR 的 LDR 输入必须是 display-referred、感知线性（sRGB/gamma），不能是线性光。新增：
  - `proxy = sRGB(SoftKnee(max(scene,0) / white))`
  - `decode = SrgbToLinear(proxy) * white`
  - 锚点 `nr_color` 保持线性；只把模型残差叠回原生 HDR 帧；NRS 残差数学未改。
  - 白点默认 **203 nits**（BT.2408；`203/80 = 2.5375`）。
- **XeSS-FG fmt10 崩溃**：`InitFromSwapChain` 对 fp16/scRGB 返回 `-4`，失败路径约 50 ms 后崩。新增 `XeFgFormatGate=auto`：fmt10 不 handover，1× 继续，不崩。
- **KCD2 HDR10 quirk（可选，默认关）**：KCD2 自带 `r_HDRPipeline=2`（HDR10），但 `r_HDROutput` 回调会覆盖 `user.cfg`。`Kcd2Hdr10=1` 时，校验 `WHGame.dll` 的 `timestamp=0x6A350E20 / image=0x05B2D000` 和 175 字节回调，把 `RVA 0x1DEC4C0 + 0x80` 的 `mov edx,1` 改成 `mov edx,2`。**只改内存 1 字节，不改文件，重启恢复；签名不匹配自动跳过。**

### 新增键

```ini
NrHdrScrgb=auto        ; 缺省/auto：fmt10 开，fmt24/28 关；1 显式开；0 关
NrHdrWhiteNits=203     ; 白点；80 = scene/1.0（诊断）
XeFgFormatGate=auto    ; 缺省/auto：fmt10 不交给 XeSS-FG；1 显式；0 旧崩溃行为
Kcd2Hdr10=0            ; 默认关；仅 KCD2 HDR10 + XeSS-FG 设 1
```

### 面板

- 新增 `HDR 白点` 滑条（80–1000 nits，实时；默认按钮 203）。
- 拖动写 `NrHdrWhiteNits` 并原子更新，下一帧生效，不重建 feature。
- fmt24/28 时该行显示颜色桥关闭（正常）。

### 实测

| 场景 | 结果 |
|---|---|
| KCD2 SDR（A） | `dxgi=28`、54 条 `[SEAL] fmt28`、`[NRHDR]/[HDRD]` 0 |
| KCD2 HDR scRGB + NR（C1/D） | `dxgi=10`、`[NRHDR] ON (auto)`、`[HDRD] 0`、无大块色斑、可玩；80/203 肉眼无差别 |
| KCD2 HDR scRGB + `XeFG=1` + auto gate（E） | `handover NOT armed (auto)`、无 `-4`、无崩溃；1× |
| RE4 HDR10（fmt24） | `dxgi=24`、`[NRHDR] auto off`、`[XFG][HO] HANDOVER LIVE`、60 条 `[SEAL] fmt24` |
| KCD2 HDR10 quirk + XeSS-FG（J） | `[KCD2HDR] APPLIED`、`dxgi=24`、`HANDOVER LIVE fmt 24`、64 条 `[SEAL] fmt24` |

### 构建

```text
2,008,064 B
SHA-256 D6BF198778ADFB674B07E0A667E2DC1A0A482F2EDAAD52E0F0BD64AB77B92DAC
2026-12-05 13:04:16
```

### 注意

- KCD2 quirk 只对特定 `WHGame.dll` 版本有效；游戏更新后请重新核对，失败会安全跳过。
- 颜色桥只在 `NRScale < 1` 的 NRS 路生效；`NRScale=1` 的 `nr16` 路未接。
- 只在 KCD2 与 RE4 上实测；其它 HDR 游戏需自行看 `[P9.0] dxgi=` 并验证。
- 不要在 scRGB 游戏里期待 XeSS-FG；`XeFgFormatGate=auto` 只保证不崩，画面是 1×。
- 不要 patch `libxess_fg.dll` 的格式检查。

## 2026-12-06 — FSR2 → DLSS：原生 FSR2 换超分，帧生成改从 DLSS evaluate 取料

- 新增 `fsr2_core`（FSR2 pass 链、cbFSR2 契约、accumulate 替换点）、`fsr2_dlss`（游戏设备上的 NGX SR：create / 每帧参数 / evaluate / release）、`alt_fsr2_hook`（legacy `ffxFsr2ContextDispatch`）、RE4 2.1 与 DI2 2.2 的 profile、camera provider、AOB scan。
- 结构：A（FSR2 取料）/ B（换 DLSS）/ C（DLSS 取料）三段解耦；`FfxBackend=1` 时 A 让位，C 在自己的 evaluate 处取契约，一事实一写者。
- 部署：`nvngx_dlss.dll` 必须与 exe 同目录（缺 → `Available=0`、`CreateFeature 0xBAD0000B`）。`Calib` 保持 0，内联钩是唯一入口。
- 实测：DI2 evaluate 2400/2400、深度 kept 2322/2402；RE4 evaluate 600/600、kept 1197/1201（stale=0）；KCD2 原生 DLSS 只走 C（`captured 1880/1880`）；三款 0 崩溃。不转换路径（`FfxBackend=0`）保留，FSR2 自身的条纹仍在。
