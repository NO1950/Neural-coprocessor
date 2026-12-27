# Neural Coprocessor / MGPU Bridge（2026-12-27：Feeder 兜底 · 一份通用 INI · 大扫除）

**让第二张显卡跑游戏的 DLSS 神经渲染，第一张显卡继续渲染游戏。**

> **给玩家的最简规则**：**看到实际游戏画面再按 End 就行。** 有原生超分的游戏会自动走原生；没有原生超分的老游戏（如 BO3、只狼）用 **Feeder 兜底**。不要在标题/读盘/菜单阶段按 End。

**[English](README_EN.md)** | **简体中文**

![release](https://img.shields.io/badge/release-feeder--dx11--20261227-orange)
![platform](https://img.shields.io/badge/platform-Windows%20x64-blue)
![license](https://img.shields.io/badge/license-MIT-green)

**[下载](https://github.com/NO1950/Neural-coprocessor/releases/latest)** · **[English](README_EN.md)** · **[12-27 更新（人话版）](docs/UPDATE_20261227_ZH.md)** · **[HDR 说明](docs/HDR_20261205_ZH.md)** · **[Issues](https://github.com/NO1950/Neural-coprocessor/issues)**

本仓库是 [`maohgad-web/Neural-coprocessor`](https://github.com/maohgad-web/Neural-coprocessor) 0.6.0 的维护分支（fork），默认分支为 `pr/060-xess-fg`。**当前版本（2026-12-27 最终版，构建 BFB917AF）** = clean-060 的延续：在 12-24 的契约 owner / 同帧 GuideRecord / 手动 End 架构之上，加入 **Feeder 兜底提供者**（让没有原生超分的老游戏也能跑）、**Feeder 统一生命周期**（addon 自动开关光流 shader，只需一份 feed preset）、**声明深度 ARM**、**FSR2 门控**、**一份通用 INI**，并删掉旧 Calib / census / tap 学习 / 旧探针。原作者 Marcelo Guibout；本 fork 由 NO1950 维护，MIT。

> **下载 / Release**：<https://github.com/NO1950/Neural-coprocessor/releases>
>
> 最新构建：**`BFB917AF…` / 2,001,408 B / 2026-12-27 17:16:13**
>
> 包：`MGPU_Bridge_pack_20261227_full.zip`（全量，含运行库）/ `MGPU_Bridge_pack_20261227_lite.zip`（轻量，不含大件运行库）。**现在只有一份 feed preset**（`ReShadePreset.feed.ini`，包里已默认放好；不再需要选空 / DepthTap）。SHA-256 见 release 附件说明与包内 `SHA256SUMS.txt`。

---

## 2026-12-27 · 先看这一版（玩家版）

**一句话**：没有原生超分的老游戏也能用；**一份通用 INI + 一份 feed preset**；Feeder 的光流 shader 由 addon 按“原生 owner / arm 状态”自动开关（原生游戏、菜单、OFF 都不再白跑光流）；旧崩溃源删掉一大批。完整版、实测数字见 **[docs/UPDATE_20261227_ZH.md](docs/UPDATE_20261227_ZH.md)**。

### 这版最重要的 5 件事

1. **Feeder 兜底（新）**：没有原生 DLSS/FSR 的老游戏（BO3、只狼实测）也能用。Feeder 用 `DLSS5_Feed.fx` 从画面现算向量/深度；有原生超分时它主动让位。**Feeder 是一个整体**：addon 自动开关光流 shader——原生 owner 出现、桥 OFF/未 arm、Feeder=0 → 自动关；只有 `Feeder=1` + 正在 arm/已 arm + 没有原生 owner → 自动开。所以 preset 只需把 shader 加载进来（**一份 feed preset**），不用再选；原生游戏和菜单/OFF 不再白跑 84 遍光流。Feeder 画质不如原生，**老游戏建议只开 2x**。
2. **一份通用 INI**：157 键、无死键；`Feeder=1`，NGX/FFX/FSR2 钩子全开；默认 **2x**（`XeFGFrames=1`）、`NRScale=0.75`、`StructureStrength=1.0`。FSR2 键有门控，不再拖慢没有 FSR2 的游戏。
3. **声明深度 ARM**：只要游戏原生声明了深度，不需要 depth tap、不需要光流。CP2077 16:03 空 preset 实测 `DECLARED-ONLY ARM`，R87 98.36%，DMA 4.39ms；RE4 17:19 同样实测通过。
4. **大扫除**：老 Calib 校准器退役，旧普查 / 旧 tap / R280 / 旧探针删除；构建 2,254,336 → **2,001,408 B**，源码净删约 7,000 行，ctest 9/9。
5. **稳定 / GTA6**：End 重绑修复；Feeder 准入按每次 arm 重置（原生↔Feeder 可同进程切）；GTA6 LMB 的拖影/果冻根因是 **LMB 自带锁帧**，`frame_rate=0` 后正常。

### 这轮实测的游戏

| 游戏 | 最终构建 BFB917AF（RE4/BO3 已跑；其余已更新待跑） |
|---|---|
| RE4 | **过**：feed preset 光流自动 OFF、无 guides；`DECLARED-ONLY ARM`；R87 98.63/99.16%；XFG 5x；ERROR=0 |
| BO3 | **链路通过**：启动 auto-OFF → End auto-ON → guides READY、owner=feeder；R87 24.84→92.78%@4502（累计仍在升，末 300 帧约 97.3%）；DMA 9.60–9.99ms；XFG 3x；ERROR=0。17:14 同配置重绑后 98.07–98.08%；4K 重负载仍可能坏窗 |
| CP2077 | 已更新待复跑；此前空 preset：声明深度 ARM，R87 98.63→98.36%，DMA 4.39ms |
| FF7 Rebirth | 已更新待复跑；此前 R87 79→92.31%，DMA 6.30ms，5x |
| 只狼 | 已更新待复跑（feed preset 带 `CAMERA_MODEL=1`，此前用不带 camera 的旧 feed）；此前 2x R87 92.78→99.41%@4801 / 99.22%@5401，DMA 6.66ms |
| GTA6（LMB 版） | 已更新待复跑；本轮多次通过，关掉 LMB 锁帧后正常（R87 99.87/99.92%） |
| GTA6（vodka 版） | **更新后的架构未在 vodka 上实测**（旧版跑通过） |

> **GTA6 的 LMB / vodka 提醒**：用 MGPU Bridge 帧生成时，**不要用它们启动器自带的锁帧，最好完全不锁帧**（LMB：`lmb.toml` `[display] frame_rate = 0`）。锁帧会让帧节拍和 guide 对不上，出现拖影/果冻。

### 占用率安全线（重要，尤其 Feeder / 帧生成）

- **游戏渲染卡（GPU0）建议控制在 90% 以下**：用锁帧 / 限帧、或适当降低画质留出余量。GPU0 跑满时，Feeder 的光流也挤在 GPU0 上，**原始帧会掉到约 50%，帧生成效果也会变得很差**。
- **神经卡（GPU1）建议控制在 80%–90%**：不要顶到 100%。神经卡过满时，NR 与帧生成可能挤在同一个源帧间隔内算不完，超出时间就会**偶发掉帧 / 卡顿**。
- **GTA6 的 LMB / vodka**：不要用启动器自带锁帧（已知会造成拖影 / 果冻）；请用游戏内 / 其它限帧方式或降低画质，把 GPU0 压到 90% 以下。

### 怎么用（三步）

1. 解压包：只有一份 feed preset（`game_root\ReShadePreset.ini` 已是它），不用再选 preset。
2. `powershell -ExecutionPolicy Bypass -File .\deploy.ps1 -GameDir "<游戏目录>"`（自动备份旧文件；不需要 `-PresetFile`）。
3. 启动游戏 → **看到真实画面后按 End** → 等桥画面；改档位/RT 按 End OFF→ON；退出跑 `check.ps1`。

**详细版（含每款数字、preset / 光流说明、已知问题）→ [docs/UPDATE_20261227_ZH.md](docs/UPDATE_20261227_ZH.md)。**

---

> **以下为技术详细记录（12-24 起，保留给需要深入/复现的读者；第一次看可只看上面的玩家版摘要）。**

## 2026-12-24 — clean-060 架构翻新：先看全貌

**这不是一个“手动 arm”单点补丁。** clean-060 把主线从原来的“多发布者共享一张表 + 各消费者各自取数/各自判断 + 用时间猜 arm”收敛成**一条选卡 → 契约 owner → 同帧抓取 → 单帧账 → 单 GuideRecord → NR/XeFG 两消费者**的链路；**手动 End + 无时钟 fresh arm 只是最后把重绑权交回玩家的入口**。下面按主线顺序列出这次翻新的全部主要变化。

| 主线层 | 之前 | 这版 clean-060 |
|---|---|---|
| **选卡 / 卡身份** | 依赖输出数、显示器归属、名字、偏好、单候选等旁路； | 只认游戏真实 D3D 渲染设备的 LUID/物理身份；R=真实渲染卡（厂商不限），N=排除 R 后另一张可承载当前 NR 后端的实体 NVIDIA；显示接哪不参与；可选 `mgpu.selection.ini` 手工覆盖（BDF，无回退）。88 项纯策略测试 + 故障注入；CP2077 自动/手动两局通过；A 主 N 副/三实体卡仅策略未实机。 |
| **契约账本 / 单写者** | 多个发布者在同一帧 merge 到 `calibrator::table`；旧 owner/instance/geometry 与 stale table/handle 可被下一帧继续用； | 新增 `contract_owner.hpp`：每 stream/epoch 只能有一个 accepted owner；`table` 带 epoch/commit/instance/provenance；owner/instance/geometry 变化即 `EPOCH LOST`，不自动换源、不落 tap/census/carry；`request` 时开 epoch，`ARM` 前只以 bound owner 的 current declared handle/几何 sizing；`R103` 在 pending/lost 清 override；owner lost 写空 tombstone；晚到的 contract 拒绝；旧 epoch 不能偷生。严格路径的 depth/MV 必须同帧成对完整（任一缺失/拷贝失败/尺寸拒绝/句柄不在 owner 集 → 整对 withheld，`reason` 具名）。 |
| **同帧账 / 单运输** | 字段/标记散落在 `seal`、旧 `g_xfg_guides`、`xfg_frame_meta`、`g_pipe_snap` 等多个视图； | **Seal v4（512B stride）单运输记录**：owner/epoch/commit/pair、colour/depth/MV 的格式/偏移/extent/状态/valid、可选 jitter/mvscale/camera 一起过共享堆/fence；`OWNER FRAME` 以 `complete/reason/pair` 给出整帧判决；`R63`/`R78`/`R139b` 与 seal 对账。删掉旧 XeFG 原子 staging、seqlock ring、pipe snapshot 等重复视图（11C8 清理）；新增 `R188` depth churn、`R825` 发布票号 freshness、`R486d` 来源标签与 A0/A1 FIELD TRACE 诊断（A1 为 opt-in pilot）。 |
| **消费者统一：单 GuideRecord** | NR 读 GPU1 本地 flags + live table；XeFG 读自己的一套 guide 快照；同一条 guides 有两个权威视图； | 新增 per-frame `xfg_guide_record`（16-deep ring）：GPU1 unpack 写 **raw 半**（与 XeFG 是否启用无关）；下一 poll `seal_consume` 合入 seal v4 owner/epoch/commit/pair + 可选 jitter/mvscale/camera 后 finalize；**NR 只读同一 record 的 raw 半**（不再读本地 `depth_slot_valid/mvec_slot_valid/r331_*`），**XeFG tag 只读延迟 finalized record**；`[GUIDE][NR]` 打印 lookups/seen/raw/bound/handle_disagree；`[XFG][GUIDE]`/`[GUIDE][*]` 可对账。NR 的可选 jitter/mvscale/reset 仍走 live table（未全部并进 record，明确边界）；camera 仍无 frame identity。 |
| **Guide 生命周期 / Pipe=2** | 双缓冲 guide 纹理会被 CopyQueue 的 f+1 预取在 tag 前覆盖（同 owner/epoch/commit 的 record 也可能指向已被下一帧写过的纹理）； | 保留用户要求的 `Pipe=2` 时序；在 Pipe=2 + XFG handover 时**取消 f+1 CopyQueue lookahead**（普通/LateLatch/latch 分支），只保留当前帧 CQ unpack；新增 `[GUIDE][LIFE] skipped_fplus1_prefetch`；`6001` 实测 31 条最后 skipped=9001 pipe=2、`R78u cq calls=8928 = inline=8928`、R63/R78 正常、XFG tags9001 fails0；避免 record 指向的深/向纹理被 tag 前替换。**代价（失去部分 overlap/节奏）未做显示层因果测量，CQ 对 burst 的加重因素仍属探索证据；flip queue 研究按用户决定暂缓，未实现。** |
| **arm / epoch 生命周期** | AutoArm = 600 帧 + 3s 静默；严格路线 240 pending→no-contract、首帧锁 no-contract、`STABLE_NEED=240`、`DepthHoldMax`/`MVecHold*` 自动降级；无契约靠超时猜； | 默认 **手动 End**（`ArmMode=manual`），`End` OFF/ON latch + **无时钟 fresh arm**：启动 OFF 露原生；ON 等 accepted owner/depth/MVec 无超时（可 End 取消）；OFF 排空→`stream_release(true)` 释放 arm-scoped 资源但保留 device/present/XFG handover；ON 重建 NGX features（复用进程 NGX session、销毁旧 params）、transport/NR，再以新几何 arm；XFG 首张 guide present 重新 enable。严格路径删除 240/STABLE/DepthHold/MVecHold 等由时钟或帧数改变路线的状态转换；无契约只由显式 legacy 配置选择，`pending` 永不自动锁 no-contract。手动 OFF/ON 与 fresh arm 见下一节。 |
| **外部场景通知 / 请求来源** | 面板 START NOW 与 REFramework `mgpu_re_arm_now()` 共用 `ui_request_arm()`，manual 下外部场景通知也会在菜单/临时几何自动 arm； | 拆成面板 `ui_request_panel_arm()` 与外部 `ui_request_arm()`；manual 忽略 external 并日志说明一次，只有 `ArmMode=auto` 接受；`re_provider` 加 external 来源日志。修复 RE4 菜单自动 arm→入场 1920→2560 `EPOCH LOST`/初始闪。 |
| **多契约与识别扩展** | NGX/FFX/FSR2/legacy FSR2 为主，RE Scene 加入 guide owner，但 Ffx B 路与 RE provider 会同写一张表；A3 低分辨率 Scene view 可毒化 owner；TAA/LUMA 只有 tap/启发式； | RE Scene `src=5` 纳入 guide owner；B 路（`FfxBackend=1`/`FfxReplace=2` 且 chain 已 armed）为唯一 owner 时 RE provider 不再 publish 第二张表（保留身份/探针/camera）；RE4/A3-only 低分辨率 second Scene view 用主视图基线拦截、不落表；RE4 FSR2 第二 view 用 stream 输出屏幕面积拦截（此前 `SecondaryView` 误当 main）。**LUMA/TAA 是 WIP 识别扩展**：`LumaId=1` 只读识别（shader bytecode/绑定记录，不发布）；`TaaProfile=re2` A2 只识别/日志（`publish=0`，不是 owner）；`mvec_census` 扩 RT table / camera CB 检查、`dx11_producer` 调整作为 DX11/TAA 无契约路线的调查基础。**TAA A2/LUMA 尚不是契约 owner；无契约 TAA 必须显式 legacy（`DepthContract=0`、`DepthSource=0` 等），没有自动 no-contract 回退。** |
| **诊断 / 测试 / 清理** | 若干计数器各说各话，旧 `g_xfg_guides`/frame_meta/pipe_snap 等旧视图还在；没有统一的 owner frames/negative tests； | `OWNER FRAME` + reason 枚举 + `OWNER REQUEST/BOUND/LOST` + `EPOCH LOST`；`ContractFault=depth/mv` 负例在 FF7 FSR/FFX 实测（不 arm/不发布/整对 withheld）；`R825` freshness（发布票号只消费一次 Reset）；`R188` churn；`R486d` CONTRACT/COPY 标签修复；CQ/guide lifetime counters；11 个离线 exe 全部 exit0（owner rearm 390 checks、pending97、A3 96、fix2 92、基线85、选卡88、aob/camera/ffx guard PASS、旧 adapter/panel exit0）；owner fault injection exit1。 |

### 关键设计原则（这版开始按它们说话）

- **一条链、四种东西**：真实渲染物理卡 R → 游戏真实契约声明 → 抓到同一帧的字段 → 单运输/单账 → GPU1 上 NR 与 XeFG 读同一份只读视图 → 现有呈现链。不是新造一个通用 FrameAuthority 类框架；保留 ReShade add-on、GPU0 暂存、共享堆、seal/fence、现有呈现链。
- **一帧一笔账、一个角色一个写者、一次发布、两个消费者共读**：同一帧的 depth、MV、原图/颜色等各只有一个来源；生产者先决定是否成帧，消费者只做自己本来要做的 API 适配与内存/同步安全校验，不再各自投票/补字段。
- **同帧要有产出证明**：不是“最近一次 evaluate”“上一帧还热着”“零场看起来像静止”就算；accepted fresh table + 实际 landing 的 handle/copy + owner/epoch/commit/pair 共同证明。缺必要字段 → 整对 withheld；jitter/camera 等可选项缺席不否决、不伪造。
- **策略只在上游；时钟不猜路线**：选卡、owner、route、完整性与是否提交在到达消费者前一次决定；严格契约只由事件（owner/epoch/declaration/End）改变，不再由 240 帧、3 秒、600 帧或“表没来”猜。

---

## 2026-12-27 · 老 Calib 校准器退役，只保留 NGX 参数表捕获

- **`Calib` / `CalibRung` / `CalibProbe` 已从源码和活动 Ini 删除，不再读取。** 旧校准器靠改其他模块的 IAT、扫写缓存指针的数据段、私有副本探针来抓表，曾多次导致游戏崩溃；这套 installer、扫描器、探针和 `TraceNvapi` 已从 `calibrator.cpp` 删除。
- **保留的是同一张表：** `calibrator::capture()` / `store_table` / `read()` / 契约 owner ledger / `publish_external()` / FFX/FSR2/RE/Feeder 共用发布。**表捕获只由 `NgxHook=1` 的 NGX 内联钩子喂数据，且默认 always-live（每次 Evaluate 都读）**；没有 Calib 模式、没有 latch 模式、没有安装栅栏回退。`NgxHook=0` 或构建不含内联钩子时没有 NGX 表，不存在旧路兜底。
- 新日志：`[R377] NGX TABLE CAPTURE ARMED BY INLINE HOOK (always-live, source=inline-NGX)`；周期表摘要 `[R101] CALIBRATOR mode=live source=inline-NGX | creates=… releases=… live=… … evaluates=… captured=… eval-copies=…`。旧 `rung/site/slots/data-slots/modules/gpa-calls/resolved` 字段已删。
- 改动的配置：`assets/mgpu.ini` 去掉 Calib 键；CP2077 09:10 实跑确认内联 NGX 捕获的表仍供 NR、owner、Feeder/NGX 使用（`[R101] ... mode=live source=inline-NGX`，captured 随 evaluate 增长，eval-copies 在 arm 后变为 99）。**2026-12-27 09:19 已把同一 `B274…` 新 addon 部署到只狼、RE4、FF7、LMB 根目录，并删掉它们活动 `mgpu.ini` 的 Calib 键；这四款待用户实跑回归，暂不写“已验证”。** LMB 的旧 `bin\` 桥仍保留原样，实际 root `larp.exe` 入口用新 addon。**其余游戏仍装旧 addon，暂保留旧 `Calib=0`；旧二进制会把缺失的 Calib 默认成2并重新走写内存安装器，必须逐标题先换新 addon 再删键。** 旧备份/旧报告只作历史，不要把旧键写回新配置。

---

## 2026-12-27 · 旧 tap/普查残留清理（`AUDIT_0830` 续）

- **tap 兼容层与旧错误屏删除**：`probe::tap_state()`、`set_tap_self_enable()`、`note_scene_size()`、GPU1 的 `ui_set_tap_state()` / `ui_set_game_fx_absent()` 与全部调用点；`E201/E202/E203/E204` 屏幕宏和 E203/E204 分支一起删。现在不再存在恒真的 `tap_state < 0 → ERROR 204` 假条件，屏幕只按真实 arm/held 状态显示。
- **旧内容探针/实验整块删除**：`[R486]` 向量窗口、`[R257]` 三次向量单位探针、`[R811b]` 深度窗口、`StopReset`（R141g）、`StrobeCalib/StrobeHold`（R338 12 档 stepper）及对应 state/readback/调度/日志/启动说明。`MVecProbeEvery` / `DepthProbeEvery` / `StopReset` / `StrobeCalib` / `StrobeHold` 不再读取；`MVecLatchOffset` 这个仍在用的 R338 latch 保留。`R244` 深度极性自检因仍承担 F32 自愈**保留**；`DepthFunnel/DepthCarry`、`R118` 自动 eval 回退、`MVec=1` 合成对照仍承载现路线/对照，**未删**。
- **死字段/死代码**：删 `own_route_delivered/copies`、`depth_tap_a1_blocked`、`rw_idle_at`、`swapguard_said`、`mvec_fills`、`nrs_ev_fresh`、`mvec_gate_skips/mvec_carried`、`contract_fault` 等只写不读成员，以及两段编译不参与的旧 `#if 0`（flip-thread、RE A3 copies）；用引用扫描复核剩余 `stream_state` 成员无写而不读。
- **旧键名/误导注释清除**：删 `FgOurs`、`MVecFunnel`、`MVecLearned`、`MVecTap/MVecProbe/MetaProbe`、`R257/R305/R486/R811b`、`tap/census/lateral` 等旧路径注释与日志字面量；现源码只保留当前路线说明和少量明确的移除历史（如 FSR2 `CENSUS-REMOVED`）。
- **Ini 清理**：`assets/mgpu.ini` 删 `MetaProbe`、`MVecProbe`、`MVecTap`、`StrobeCalib/StrobeHold`、`MVecProbeEvery/DepthProbeEvery`、`StopReset` 及大段旧 `MVecSweep/MVecUnits/MVecExtract/MVecSource/MVecPin` 说明/死键；删掉无消费者且仍是 0.2.x 快照的 `reference/mgpuPERFORMANCE.ini`、`mgpuQUALITY.ini`。已部署新 addon 的活动配置（CP2077、只狼、RE4、FF7、LMB root）删除死键与相应注释：CP2077/RE4/FF7 各仅 StrobeCalib，Sekiro 21 个、LMB 18 个旧键；其它仍装旧 addon 的游戏配置**未改**。
- **验证**：`ALL_BUILD`/ctest 9/9 通过；构建字符串确认不再包含 `[R486]/[R257]/[R811b]`、`StopReset`、`StrobeCalib`、`MVecProbeEvery`、`DepthProbeEvery`、`E203/E204`、`ERROR 203/204`、`tap_state` 等。（真实游戏回归仍按各局日志归档。）
- **部署状态**：`1C89…` 是清理候选；`C0BB…` 加 LMB 深度行距修复（已在 10:02 局实跑确认生效：`DEPTH CONSUMER STRIDE ADOPTED`，旧 uncopyable WARN 0）；**D743…** 再加 NR guide 分辨率匹配 + MVLowRes scale 修正（`NRGuideMatch=1` 显式开启），**已只部署 LMB root**（root `larp.exe` 未动；LMB config 加 `NRGuideMatch=1`，保留用户 `NRPreset1=1`）；CP/Sekiro/RE4/FF7 仍 B274。诊断见 [LMB depth-stride](<C:/Users/Administrator/Desktop/dlss5/40_reports/DIAG_20261227_1000_LMB_DEPTH_STRIDE_ZH.md>)、[LMB NR guide 分辨率](<C:/Users/Administrator/Desktop/dlss5/40_reports/DIAG_20261227_1035_LMB_NR_GUIDE_RES_ZH.md>)；D743 待 LMB 实跑确认，其它四款未覆盖。
- **CLOSED 10:45（用户实机）**：LMB 伪影/果冻根因是 **LMB 锁帧 `lmb.toml [display] frame_rate=30`**；取消锁帧（`frame_rate=0`）即正常。上述 D743/C0BB 的尺寸/比例/行距改动**不是主因**，仅为未证实实验与代码卫生，不再宣称治 LMB。见 [CLOSED_LMB_FRAMERATE_LOCK](<C:/Users/Administrator/Desktop/dlss5/40_reports/CLOSED_20261227_1045_LMB_FRAMERATE_LOCK_ZH.md>)。
- **11:00 现场状态（覆盖上面两条）**：按用户要求清掉本轮 LMB 改动（`gpu1_context.cpp` 的 R376d 行距修复 / R850 guide-match / MVecScale 修正及 `feeder_provider.cpp` 的 scope 日志修复），源码恢复到 **1C89** 清理后快照（`00_backups/20261227_0957_before_lmb_depth_pitch_fix/src`，逐文件一致；干净重建 `E45F…` 仅差 14 字节 build 时间字符串，ctest 9/9），**现场部署归档 `1C89F62A…A345`**（2,017,792 B）。六款统一部署：CP2077、BO3、FF7、LMB root、Sekiro、RE4 → 同一 `1C89` addon + **同一份 INI `7CC6E0F9…2000`**（61,235 B = 当前 RE4 `mgpu.ini` 原样 + 末尾追加 `Feeder=1`；无任何按游戏特调）。现场备份 `00_backups/20261227_1100_before_uniform_1C89_deploy/`；部署清单 `60_packages/20261227_1100_UNIFORM_1C89_REGRESSION/`；报告 [UNIFORM 1C89 部署](<C:/Users/Administrator/Desktop/dlss5/40_reports/DEPLOY_20261227_1100_UNIFORM_1C89_REGRESSION_ZH.md>)。**用户跑六款回归，验收前不称通过。**
- **11:25 现场状态（覆盖上一条的二进制，INI 不变）**：统一 INI 把 `FfxBackend=1/FfxPassProbe=1/FfxFsr2Hook=1` 带进所有游戏，而 1C89 里 `FfxBackend/FfxPassProbe` 任一为1都会在**所有游戏**注册 FSR2 pass anchor 的 11 个 ReShade 热路径事件 + slot/resource catalog；CP2077/BO3/FF7/Sekiro 实际都没有 FSR2 pass（`FSR2 PASS SEEN=0`），旧 CP/BO3/FF7 日志 anchor=0，新日志 CP/BO3/FF7 为 1/1/4 次 `R381k ANCHOR`（FF7 是 addon 重注册4次），`R381g` 256/256/153/133 条未知 pass；RE4 是真 FSR2（10 pass/10 `R381o REPLACE`），所以旧局/新局 anchor 都正常。**修复候选 D62E**：`fsr2_core` 增加 `g_profile_pass_seen` 原子门，首个当前 profile pass 初始化前，bind/push/dispatch/barrier/copy/resource 热回调只做原子 early-return（`init_pipeline` 留着识别 pass；`FfxDumpOnce`/TAA 保持旧全路径）；真实 FSR2 标题 pass 初始化后照旧全开。**六款已全部部署 D62E `D62ED19F…7082`（1,998,848 B）+ 原统一 INI `7CC6E0F9…2000`**；备份 `00_backups/20261227_1125_before_anchor_gate_CP_BO3/`、`..._remaining4/`；包 `60_packages/20261227_1125_UNIFORM_D62E/`；诊断 [FSR2 anchor gate](<C:/Users/Administrator/Desktop/dlss5/40_reports/DIAG_20261227_1125_FSR2_ANCHOR_GATE_ZH.md>)。**FF7 “NR 被卡掉→XeFG 不对齐”日志未直接证明 XFG 显式丢帧（gap=0/framesPresented5，R87 88.21%@1 反好于旧 71.12%@1）；已证的是探针热路径与 SEAL lat 新50–73ms vs 旧30–47ms。等用户复测，验收前不称通过。**
- **12:22 回退状态（覆盖上条；停止排查）**：按用户要求，源码与六款现场全部回退到 **END统合完成 / calib清理前**。源码=`20_builds/20261227_0828_END_UNIFY_FINAL_2B30/src`（与`00_backups/20261227_0838_before_calib_purge/src`同），2B30 `2B302708…31D5`/2,039,296B（CP 08:22 END统合实跑）。CP=2B30+0838原`CP2077.mgpu.ini`(69BBF72D…, XeFGFrames1, Feeder1, NgxHook1, NRScale.80)+原ReShade/preset(ACA8AB25…, DLSS5_Feed enabled)；FF7/RE4=978DC4B7+0919备份ini；Sekiro/LMB=82857303+0919备份ini；BO3=FE1069D5+1100备份ini/ReShade。回退前现场全量备份 `00_backups/20261227_1225_before_END_2B30_rollback/`。报告 [ROLLBACK END 2B30](<C:/Users/Administrator/Desktop/dlss5/40_reports/ROLLBACK_20261227_1225_END_2B30_ZH.md>)。**边界**：2B30仅在CP 08:22 Balanced验证；其它为各自calib前历史构建、未再实跑；本轮不再宣称任何修复。

---

## 用户可见行为（最后一步）：手动 End arm；游戏内改超分挡位无需重启

**一句话**：默认不再自动 arm；进游戏看到原生画面后按 **End** 启动；之后在游戏里改 DLSS/FSR 超分挡位或 RT，按 **End OFF → End ON** 走一次 fresh arm 即可生效，**不需要退出游戏**。

**玩家最简规则**：**看到实际游戏画面再按 End 就行**（不用等很久，也不用先看日志）。游戏能正常出画，基本八九成有原生超分，会自动给出向量/深度；如果没有原生超分、或者游戏本身没有提供这些声明，那大概率就是该 **Feeder 兜底** 的场景。实际日志以 `OWNER FRAME` / `R63` / `R78` 为准。

### 先读：手动 arm（默认）

- 启动默认 **OFF**：桥窗口隐藏，看到原生游戏画面；`AutoArm=1` 在 manual 下**被忽略**。默认 RE4 `mgpu.ini` 没写 `ArmMode`/`ArmKey`，行为就是代码默认 **`ArmMode=manual`、`ArmKey=End`**。
- 进到可操作 gameplay 后按 **End** 一次 → 桥 fresh arm，**无超时**等 owner/depth/MVec；成功日志 `[MGPU][ARM] fresh arm has a sealed frame`。
- 再按 End → OFF（排空旧流水、释放 arm-scoped 资源，保留 device/present/XFG handover）；第三次按 → ON，按当前 owner/几何重建。
- **不要在标题/读盘/菜单阶段按 End**：会 arm 到临时几何，进 gameplay 后 owner geometry 变化会 `EPOCH LOST`、guides withheld；进 gameplay 后 End OFF→ON 即可。启动页久留不会消耗任何超时。
- 可选：`ArmMode=auto` 才启用 AutoArm + REFramework 外部通知；`ArmKey` 可配（默认 End）。建议保持 manual。

### 游戏中改超分挡位 / RT：End OFF→ON，不重启

改 DLSS/FSR 质量档、FSR 模式或 RT 等 **render-side** 设置后，旧 owner 会因 instance/geometry 改变而 `EPOCH LOST`；按 End OFF 排空并释放旧 arm-scoped 资源，再按 End ON 开新 epoch：复用 NGX session（不重复 Init）、销毁旧 params、按新几何重建 feature/transport，XFG 在第一帧新 guides 到来时重新 enable。

- 适用：游戏内超分质量/模式、RT 等 **render-side** 变化（输出 swapchain 不变）。
- 不保证：改实际显示分辨率/全屏模式导致 **app swapchain 重建**；这类需重启/专门的 chain re-arm。
- RE4 5892 实测：4 次 End OFF/ON、5 次 arm、4 次 NGX session 复用、10 次 `CreateFeature Success`、4 次 `DestroyParameters Success`、5 次 XFG generation 重开；末段 `OWNER FRAME complete=yes pair=both`、`XFG GUIDE pair=1`、`tags=4201 fails=0`。
- **2026-12-27 End 生命周期修补（CP2077 实跑）**：
  - fresh arm 的 `CreateFeature` 初始化栅栏现在**复验 `GetCompletedValue() >= target`** 才放行，不再把共享自动复位事件的提前唤醒当完成（07:42 日志：target=2 / completed=1 / wait=WAIT_OBJECT_0）。修后多次 End OFF→ON 不再 TDR。
  - **Feeder 准入门改为 arm 级**：显式 End ON 推进一次 provider-selection epoch（owner 的 `reset_serial`，同时清掉上一 arm 的 `lost_src`）；Feeder 在游戏线程消费该 token，重读 `Feeder=1`、清本地 native veto、置新表 `reset=1`，并让第一帧给原生一次发布机会。**同一 arm/epoch 内仍是单 owner、native 先到 Feeder 让位**；游戏内换模式后按一次 End OFF→ON 就开始下一 arm。
  - CP2077 同进程回环实测：NGX（DLSS）→ End → **TAA 后 Feeder 绑定**（`BOUND owner=8`、`CONSUMER READY owner_src=8`）→ End → **回 DLSS 后恢复 NGX**（`BOUND owner=1`、`CONSUMER READY owner_src=1`）。完整证据见 `40_reports/END_LIFECYCLE_20261227_0800_ARM_SCOPED_FEEDER_ZH.md`。
  - 边界：`NgxHook/FfxHook/FfxBackend/TaaBackendBridge/TaaProfile/DepthTransport` 等**钩子或事件注册**仍是启动时一次性，不在本版热切换范围；XeFG 的冷启动 `XeFG=0`→运行中开 `1`→End 延迟接管代码已写但未独立实跑，已选热重绑/`XeFGGen`/倍率路径也未做全覆盖；换 guide/provider 的 arm 后应重新看 `genResult`，不要以“有桥画面”推定帧生成仍在插帧。

### 补充运行细节

- **契约 owner / guide 账本**：严格配置（`DepthContract=1` 或 `DepthSource=1/4`）下每 stream/epoch 只绑定一个 depth+MV owner；缺字段/拷贝失败/尺寸拒绝/句柄不属 owner 时整对 withheld，不再逐字段回退 tap/census/carry；owner/instance/geometry 变化 → `EPOCH LOST`，只能显式新 epoch 重绑。
- **删除时钟猜路线**：严格路径不再有 `240 pending → no-contract`、`STABLE_NEED=240`、`DepthHoldMax` 自动无 depth 等状态转换；无契约路线只由显式 legacy 配置选择（`DepthContract=0`、`DepthSource=0` 等），`pending` 永不自动变 `no_contract`。
- **CP2077 菜单 churn 修复**：`handle_set` 改为 rolling recent window（32）：满则淘汰最旧、新 handle 必入窗；owner/epoch/instance/geometry 规则不变，菜单/背包切换不限总次数、内存固定。B7AA 在 CP2077 切菜单 60+ 次：`depth-handle-not-owned=0`、`ERROR=0`、`EPOCH LOST=0`、`R188=164`、`tags=2401 fails=0`，无闪烁/帧生成正常。
- **外部场景通知不再冒充操作员**：REFramework `mgpu_re_arm_now()` 与面板 START NOW 拆成两个请求；manual 忽略 external（日志说明一次），只有 auto 接受。RE4 菜单自动 arm→入场几何丢失/初始闪由此修复。
- **其它**：单 owner RE provider 约束、adapter selection 接口、NR/XeFG 共用 GuideRecord、Pipe=2 guide lifetime（取消 f+1 CQ lookahead）、`R188` depth churn 观测等。细节见 [12-24 更新](docs/UPDATE_20261224_ZH.md) 与 `CHANGELOG.md`。

### 已验证 / 边界

| 构建 | 游戏 / 路径 | 结果 |
|---|---|---|
| **B7AA** | **CP2077 / NGX** | 手动 End；60+ 次菜单：`depth-handle-not-owned=0`、`ERROR=0`、`EPOCH LOST=0`、`R188=164`、`tags=2401 fails=0`；无闪烁、FG 正常 |
| **B7AA** | **FF7 Rebirth / FSR(FFX)→DLSS(NGX)** | 手动 End 多轮；owner=ffx 与 owner=ngx 均 `complete=yes`；用户无可见回归（日志含旧有 f=2,3 两条 BAD MAGIC） |
| **6F22** | **CP2077 / NGX** | `depth-handle-not-owned=0`、`ERROR=0`、`R188=112`；无闪烁、FG 正常 |
| **5892** | **RE4 / FSR2→DLSS** | 4 次 End OFF/ON、fresh arm、NGX 复用、XFG pause/resume、末段 complete/both |

**边界**：仅覆盖 render-side 变化（输出 swapchain 不变）；严格配置下无 owner 只等/withhold，无自动 no-contract 回退；**无契约 TAA** 必须显式 legacy 配置（TAA A2/LUMA 当前只识别，不是 owner）；**CP2077 自带 FSR2.1/TAA** 不在 FFX 钩子覆盖内，请用 DLSS（NGX）或 Feeder 兜底（旧 `MVecTap`/候选普查已删除，没有 tap 回退）；`handle_set` 为 rolling32（当前 fresh handle 必接受，滑出窗口旧 handle 仍拒绝）。不是全游戏矩阵。

**包（默认文件 = RE4 实测部署）**：
- 全量 `MGPU_Bridge_pack_20261224_full.zip`（278,088,940 B / 43 文件 / SHA-256 `dcd2af6d…112304`）：RE4 默认 `nvngx.dll_mgpu_bridge.addon64`（B7AA）、`mgpu.ini`（62,229 B / `FBD4EE1A…028B2`）、`panel_simple.txt`（7,433 B / `B42E8471…19809`；33 控件行全注册 + 33 `ui.*` 标签）、REFramework/ReShade/DLSS/XeSS 库、depth tap、runtime、文档/脚本/源码。
- 轻量 `MGPU_Bridge_pack_20261224_lite.zip`（14,865,952 B / 27 文件 / SHA-256 `4f64aa81…7643d6`）：只含 `dinput8.dll`、addon、`mgpu.ini`、`panel_simple.txt`、`re2_fw_config.txt`、depth tap、文档/脚本/源码；不含 ReShade/DLSS/XeSS 大件，需机器上已有。
- 两包都带 `deploy.ps1`（自动备份 `*.bak_<时间戳>`）与新版 `check.ps1`（七条判据：加载/配置/B7AA 身份/manual 启动/End→ON/fresh frame/complete frame）。安装：关游戏 → `game_root\` 复制到 exe 同目录 → 进 gameplay 按 End → 首次验收。

> **以下为历史版本记录（12-08 及更早）**。其中“REFramework 自动 arm / AutoArm 自动 arm”的说明已被 12-24 的手动 End 默认取代；保留原文仅供追溯。当前默认行为以本节为准。

---

## 2026-12-08（续）新增：FFX 路线的证据纪律（`fsr-evidence-20261208`）

（`fsr-evidence-20261208`）

**一句话**：这一版不加能力，只把 FFX（A 段）路线上的**量具与结论**变成有证据的。六件事，每条都有判据行。

| 件 | 做什么 | 判据（日志） |
|---|---|---|
| **注入有界** | `FfxDescTest=1` 只拒前 N 帧（`FfxDescTestCount`，默认 1），之后照常发布 | 注入局 `desc-bad=1` 后 `published` 继续涨（旧版 `desc-bad=2276 published=0`） |
| **create 上限** | `maxRenderSize` / `maxUpscaleSize` 真进守卫：超上限拒绝，低于上限合法（动态分辨率） | `render-exceeds-create` / `upscale-exceeds-create` |
| **调试视图** | `DRAW_DEBUG_VIEW` 置位 ⇒ 该帧不发布、不进车道、不喂相机 | `[R381] FSR DISPATCH DRAW_DEBUG_VIEW`、`debug-view=` |
| **镜头行** | 镜头键改在 `init()` 读；`DECLARED / NOW USABLE / CHANGED` 三段；新增 `implies hFOV=`；`FOV SUSPECT` 只对不可能的垂直 FOV | KCD2：`fovY=1.2492 rad (71.57 deg) … implies hFOV=105.00 deg at aspect 1.808` |
| **标题结论要契约** | `[R311e]` 改写 `MVecTap=0 + MVecExtractOff=1`；两处"关掉向量"的写盘必须先在本会话见过一次契约 | `is NOT written (no contract was observed in this session)` |
| **非 N 卡诊断** | `FfxBackend=1` 在非 NVIDIA 渲染设备上警告一次（只诊断，不拒绝） | `FfxBackend=1 ON A RENDER DEVICE THAT IS NOT NVIDIA (vendor 0x…)`；N 卡上不出现 |

**为什么会有这一版**：KCD2 在 12-07 有一局能出帧（`framesPresented=2 genResult=0`），之后全输（先 `-14`、再 `gen_enabled=0`）。复盘下来是一条 ini 键——故障注入局整局拒帧 ⇒ 契约表永远空 ⇒ 某个模块把"本标题没有向量"写进 ini ⇒ 之后每一局都在标题自己的 FSR 上下文出现之前 30–38 s 就把向量车道降成 synthetic，帧生成拿不到向量。两处修法（注入有界 + 没有证据不许下结论）**都不看标题、不看厂商**。

**实测**：注入局 `desc-bad=1` 后恢复发布（`published=81 → 1281`）；正常局 `desc-bad=0 | debug-view=0`、`xfg_note_mvec=577 → 2377`、`presents=2400 framesPresented=2 gen_enabled=1 genResult=0`、`[R63] 2701/2701`、`DEVICE_HUNG 0`；离线守卫测试 `RESULT: PASS (0 failures)`。

**未证明**：真正的调试视图标题、非 NVIDIA 渲染设备、首帧退化的标题都没有实机样本；R2 的注入验收局仍待跑。详见 [`docs/UPDATE_20261208_ZH.md`](docs/UPDATE_20261208_ZH.md)。

## 2026-12-08 新增：FSR 全系（3.1 / 4.x）的适用性从"猜"变成"自证"

**一句话**：FSR 4 与 FSR 3.1 **共用 FFX API、共用同一个 432 字节的 upscale dispatch 布局**（编译 AMD 的 v1.1.3 / v2.1.0 / v2.4.0 三个头文件逐字段核对）；真正变的是**创建期的版本协商**。所以"这个 FSR 游戏能不能接"只取决于**它走不走 FFX API**，与 FSR 大版本号无关。

### 三件新东西

| 件 | 做什么 | 判据（日志） |
|---|---|---|
| **A1 编译期钉版** | SDK 钉 `7539ae8b`（tag v2.4.0，`FFX_UPSCALER_VERSION=4.1.2`）；12 条新 `static_assert` 覆盖 dispatch 的 exposure/sharpness/camera/flags 与 create 的两个 max 尺寸——**布局一变就编译失败** | 启动行 `FFX_UPSCALER_VERSION=0x01001002 (4.1.2 …)`、`sizeof(dispatch)=432`、`sizeof(resource)=48` |
| **A2 运行期读版本** | 沿 create 的 pNext 链（≤8 跳，有界 + SEH）找 `0x0001000B`，解成 `major.minor.patch`；**3.1.x 时代的标题不会发它**，所以"没看到"必须被说成"标题没发" | `UPSCALER VERSION: the title requested 4.1.2 (0x…)` 或 `… sends no version descriptor … (1 pNext link walked)`；`version table: 3.x/4.0.x/4.1.x -> layout_432` |
| **A3 描述符守卫** | `publish_external` 前跑九条具名检查（四件非空 / render>0 / upscale≥render / output 尺寸对账 / \|jitter\|≤1 / 向量格式白名单）。任一不过 ⇒ **该帧什么都不上交**，游戏自己的 FSR 照画 | `UNKNOWN FSR DESCRIPTOR VERSION (type=0x00010001, hex=…, check=<名>)`；`desc-bad=` 计数 |

**故障注入**：`FfxDescTest=1` ⇒ 每帧被守卫拒绝，**恰好一条** `check=injected` 报警，`published` 不再增长（这是"量具必须被看到报警"的自证开关；默认关）。

**离线自证**：`tests/ffx_desc_guard_test.cpp` 把九条检查各构造一次失败逐条跑通（不依赖游戏/D3D12）。

### 现场抓到的一处**静默错读**（本轮最值钱的一条）

`FfxApiResourceDescription::format` **不是 DXGI_FORMAT**，而是 AMD 自己的 `FfxApiSurfaceFormat`（两套编号毫无关系，且 AMD 的枚举里连深度格式都没有）。同一帧的双源证据钉死了它：描述符 `mvec=18`（=AMD `R16G16_FLOAT`）而资源本身是 `DXGI 34`（=`R16G16_FLOAT`）；描述符 `depth=8`（`R32_UINT`）而资源是 `DXGI 44`（`D24_UNORM_S8_UINT`）。新增的 `RESOURCE FORMATS` 一行把两套编号同帧并列，供以后核对。

### 实测（同一构建 `CB1E1ACC` / 2,148,352 B）

| 标题 | 读数 | 判定 |
|---|---|---|
| KCD2（FFX API） | `dispatch=710 upscale=710 published=710 desc-bad=0`、`[R63] 902/901`、`[R78] copies=902`、`[XFG] framesPresented=2 genResult=0`、`DEVICE_HUNG 0` | ✅ 0 条 UNKNOWN |
| KCD2（`FfxDescTest=1`） | 1 条 `check=injected`、`published=0`、`desc-bad=2276`、其余消费端 100%、`DEVICE_HUNG 0` | ✅ 注入自证 |
| RE4（pass 链） | `[R381o] REPLACE accumulate #600`、`[R63] f=601 valid=601`、`[R78] copies=601`、`[XFG] framesPresented=5 genResult=0` | ✅ 未受影响 |
| DI2（pass 链，legacy FSR2） | 只换二进制、ini 不动（`FfxBackend=0`）：`[R381] no FidelityFX API DLL is loaded yet`、`[R381f] HOOK LIVE via exe export`、`[R63] f=2701 valid=2701`、`[R78] copies=2548 missing=153`、`[R809c] kept=2542 stale=85`、`[XFG] presents=2400 framesPresented=5 genResult=0`、`DEVICE_HUNG 0` | ✅（`[R63]`/`[XFG]` 与 12-07 基线逐字相同；`[R78]` 94.3% vs 97.4%，不同存档/场景，未归因） |

> 详版：`40_reports/RUN_20261208_FSR_universality_ZH.md`（含版本表、覆盖矩阵、更正记录）。

## 2026-12-07 新增：整合 REFramework（RE Engine 全系可用）

**一句话**：把 REFramework 编进游戏进程做 **A 段识别**——每帧从引擎的 Scene render layer 发布 colour / depth / velocity（provider `src=5`，与 NGX/FFX/FSR2 并列）；桥继续做 **B 段神经渲染**（DLSS-NR）与 **C 段消费者**（XeSS-FG）。识别来自框架 SDK 而不是按标题写死的数据，所以**理论上支持所有 REFramework 适配过的 RE Engine 游戏**；目前已在 **RE2（纯 TAA）**、**RE4（FSR2）**、**KCD2（原生 DLSS，24 位声明深度）**、**DI2（FSR2 2.2）** 上实测。

### 本版修复

- **键盘被抢 / Alt+Tab 失效** = REFramework 的 `DInputHook` 对游戏键盘设备做 `Unacquire → SetCooperativeLevel(FOREGROUND) → Acquire`：保留钩子、移除副作用；`WindowsMessageHook` 不再安装；ImGui 帧不再启动。
- **神经画面被游戏窗口盖住** = `DispFollow=0` 时桥窗口只在创建时 topmost 一次：公共键 `DispFollow=1`（游戏持前台 → 重申 topmost；否则 `SW_HIDE`，Alt+Tab 才能露桌面）。
- **arm 时机不确定** = 桥自己猜（600 帧 + 3 s 链静默）：改由框架在第一帧 gameplay 调 `mgpu_re_arm_now()`（与面板 START NOW、热键同一条路）。
- **`MVecScale` 的符号**：`xess_fg.cpp` 原来对声明值取 `fabs`，把 RE2 的 `(1476.5, -830.5)` 喂成正值导致 pitch 反向；改为带符号透传。
- **框架菜单退休**：启动即关（`MenuKey_V2=-1`、`MenuOpen=false`），ReShade 面板只剩 `MGPU Bridge` 一个页签。

### 换标题要不要填键：默认不用

A3 走 REFramework SDK；桥内 `taa_ref_catalog.hpp` 收录 14 个标题的 TDB / 运行时布局 / 反射名（`DepthStencilTex` / `VelocityTarget` / `HDRTarget` / `SceneInfo`，全系同一套）/ 速度解码分支；`MVecScale` 按 REFramework 的 `update_motion_scale` = `±render/2` 自动推导，`[R258]` warp test 可复核。**默认不需要填任何键**；只有标题不在表里、要走 A2 的 TAA-pass 路线、或要覆盖自动值时才手动填——`TaaProfile` 只服务 A2（一行 = 一个 TAA 像素 pass 的 `pass_id` + 槽位 + 尺度/极性），A3 不需要它。

### 已验证（2026-12-07，同一构建 `520A1D3E` / 2,141,184 B / built 01:01:39）

| 标题 | 路径 | 关键读数 |
|---|---|---|
| RE2（纯 TAA） | A3→NR→XeFG | `[A3-PROBE] publish=1`、`[REP] publish=1 src=5`、`[P4.1] Init_Ext Success`、`[R63] mode=1`、`[R454] foreground follow ON` |
| RE4（FSR2） | A→B→C | `[R63] f=4501 valid=4501 invalid=0`、`[R78] copies=4501 missing=0`、`[XFG] presents=4200 framesPresented=5 genResult=0` |
| DI2（FSR2 2.2） | A→B→C | `[R63] f=2701 valid=2701`、`[R78] copies=2631 missing=70`、`[XFG] presents=2400 framesPresented=5 genResult=0` |
| KCD2（原生 DLSS + 24 位深度） | C | `[R376d] lane class=UNORM24`、`[R63] f=1201 valid=1201 class-rejected=0`、`[R78] copies=1201 missing=0`、`[R809c] kept=1185 stale=0`、`[R811b] src=declared fmt=46 zero=0.0%`、`[XFG] presents=1200 framesPresented=2 genResult=0` |

四款均 `DEVICE_HUNG: 0`。KCD2 的 24 位声明深度（DXGI 44）现在按格式类建车道（`dst fmt=46`，44→46 位精确），不再退回 tap。

### 包

- **`REFramework_pack_20261207_full.zip`**（全量）：43 文件 / 418.9 MB，含 `source\`（我们改过的 REFramework 与 Bridge 源码补丁 + 可复现性证据）；
- **`REFramework_pack_20261207_lite.zip`**（轻量）：29 文件 / 24.6 MB（只含我们自己的代码 + 配置 + 面板 + tap + 文档）；
- 两包都带 `check.ps1`（七条判据）与 `SHA256SUMS.txt`。

## 2026-12-06 新增：FSR2 → DLSS（原生 FSR2 游戏换超分，帧生成从 DLSS 的 evaluate 取料）

**一句话**：原生 FSR2 游戏可以把 accumulate 换成 DLSS，帧生成的深度/向量从**同一次 DLSS evaluate** 取（同一帧、同一句柄）；不转换的玩家仍走原来的 FSR2 直连。

### 三段模型（本分支现在的结构）

| 段 | 适用 | 只做一件事 | 判据 |
|---|---|---|---|
| A | 原生 FSR2 | FSR2 链取深度/向量 → 契约 → 消费者 | `[R381i] CONTRACT from the pass chain` + `[R376] ACTIVE … at the game's FSR upscale call` |
| B | 原生 FSR2 | 把 FSR2 accumulate 换成 DLSS，换完即结束 | `[R381p] DLSS evaluate … Success`、`[R381o] REPLACE` |
| C | 任何 DLSS 游戏 | 在 NGX evaluate 处取契约 → 消费者 | `[R101] evaluates==captured`、`[R376] ACTIVE … at the game's DLSS evaluate` |

合法组合只有 `A→消费者`、`B`、`C→消费者`；`A+C`、`B+C` 会产生两个写者。`FfxBackend=1` 时 A 自动让位（`publish_contract` 里的 `b_replaces` 闸）。

### 部署（新增一个必须的文件）

`nvngx_dlss.dll` 必须和游戏 exe 同目录。缺它的表现是 `[R381p] … capability: Available=0 … FeatureInitResult=0xBAD00004`，接着 `CreateFeature` 返回 `0xBAD0000B`，替换一次都不发生。补上后同一构建 `Available=1`。完整包已带；轻量包不带。

### 实测（2026-12-06，单机；构建 `2,108,928 B` / `7A8CAD52…`）

| 游戏 | 路径 | 读数 | 画面 |
|---|---|---|---|
| Dead Island 2（FSR2 2.2） | A→B→C | evaluate 2400/2400 Success；`captured 2611/2611`；深度 kept **2322/2402（96.7%）**；向量 2332/2402；`framesPresented=5 genResult=0`；0 崩溃 | 无伪影、无闪烁、无条纹 |
| Resident Evil 4（FSR2 2.1） | A→B→C | evaluate `#600` Success；`captured == evaluates`；深度 kept **1197/1201，stale=0**（state 0xC0）；向量 1202/1201；`framesPresented=5`；0 崩溃 | 正常 |
| Kingdom Come 2（原生 DLSS） | 只 C | `captured 1880/1880`；向量 1802/1801；`framesPresented=2 genResult=0`；0 崩溃 | 正常 |
| Dead Island 2 | 只 A（`FfxBackend=0`） | 深度 kept 2023/2101；向量 2031/2101；`framesPresented=5` | 闪烁无、**条纹在**（FSR2 上采样自带） |

~~KCD2 的声明深度是 24 位（`R24G8_TYPELESS`），车道是 `R32_FLOAT`，被格式族拒（`refused: format 960`）——深度仍由 ReShade tap 提供，画面正常；这是旧有覆盖缺口，不是本版回归。~~

> **2026-12-06 16:46 更新（构建 `2,114,048 B` / `C8309E9D…`，尚未重新打包）**：上一句已作废。车道现在按**源的格式类**建：KCD2 的 24 位声明深度进 `R24_UNORM_X8_TYPELESS`（fmt 46）车道，不再被格式族拒。实测一局：`[R376d] lane class=UNORM24 lane fmt=46`、`[R376] copied 3360/3600`（差 240 全是 arm 前 `not-armed`）、`[R63] producer valid=3901/3901 class-rejected=0`、`[R811b] src=declared fmt=46 zero=0%`、`[XFG][HO] presents=3600 framesPresented=2 genResult=0`、0 条 `DEVICE_HUNG`；RE4/DI2 回归见 `40_reports/RUN_20261206_1700_KCD2_24bit_depth_class_ZH.md`。44/45 不能直接做车道纹理（44 typeless、45 depth-only），46 是这一族里能做 SRV 的成员，理由与设备读数在该报告 §2.3/§1.1。

### 包

- 完整包 `FSR2DLSS_pack_20261206_full.zip`（≈278 MB）：add-on + `nvngx_dlss.dll` + `nvngx_dlssd.dll` + XeSS DLL/模型 + ReShade + VC 运行库。
- 轻量包 `FSR2DLSS_pack_20261206_lite.zip`（≈0.95 MB）：只有 add-on + ini + 深度 tap + 文档。

## 2026-12-05 重要结论（先读这一段）

这次更新**只证明了一件事**：

> **scRGB 线性 HDR（FP16，`DXGI_FORMAT_R16G16B16A16_FLOAT`，日志里 `dxgi=10`）的游戏，现在能跑通 NR（DLSS Neural Rendering），画面正常、不崩。**
>
> **但如果想在这种格式的 HDR 游戏里同时开 HDR 和 XeSS 帧生成，scRGB 这条路走不通。** 只有两个选择：
>
> 1. **看看这款游戏是否像 KCD2 一样，官方自己内置了 HDR10 输出通道**（KCD2 是 `r_HDRPipeline=2`）。有，就切到 HDR10（`fmt24` / `R10G10B10A2` / PQ），XeSS-FG 才能接管；KCD2 的官方回调会把 `user.cfg` 里的 2 覆盖回 1，所以本版提供了一个**默认关、只对精确 `WHGame.dll` 版本生效的一字节内存 quirk**（`Kcd2Hdr10=1`）。
> 2. **在这款游戏里放弃 HDR，只开 XeSS-FG。**

原因不是我们的门控，也不是驱动问题：**DLSS Frame Generation 和 XeSS-FG 的开发者指南都明确写着，HDR 只支持 HDR10 / `R10G10B10A2_UNORM` / BT.2100，不支持 FP16 和 scRGB。** XeSS-FG 指南原文：

> *“XeSS-FG provides support for HDR displays with the `R10G10B10A2_UNORM` pixel format. … must be in HDR10 / BT.2100 color space.”*
>
> *“Please note that XeSS-FG does not support the FP16 HDR format and scRGB color space.”*

所以：

- **scRGB 线性 HDR + NR**：本版可以，靠颜色桥（`NrHdrScrgb=auto`）。
- **scRGB 线性 HDR + HDR + XeSS-FG**：**不行**；`XeFgFormatGate=auto` 会安全地退回 1×，不崩，但也没有帧生成。
- **HDR10（fmt24）+ NR + XeSS-FG**：可以；RE4 已验证，KCD2 用 `Kcd2Hdr10=1` 切到它自己的 HDR10 通道后也验证通过。
- **没有 HDR10 通道的 scRGB HDR 游戏**：只能在“HDR 无 FG”和“SDR 有 FG”之间选一个。

---

## 这个版本是什么

MGPU Bridge 是一个 **ReShade add-on**（`.addon64`，日志前缀 `[MGPU]`），不是驱动、不是游戏补丁、不是 SLI。游戏正常渲染完一帧后，add-on 把这帧交给第二张显卡上的 DLSS 神经渲染，再把结果送回主卡合成。它不修改游戏文件，也不要求游戏原生支持 DLSS。

**两个基线要分清**：作者原版 **0.6.0** 是起点；`pr/060-xess-fg` 不是“0.6.0 + HDR 补丁”。它先在干净的 0.6.0 上补了 0.5.1 的四条通道（向量 / 深度 / 游戏自带 FG / 深度保持），再加窗口、面板、实时倍率、R301 和 XeSS-FG，最后才是本次 HDR。截至 2026-12-05，`0.6.0..HEAD` 共 **19 个提交、52 个文件、约 +13.2k/−0.8k 行（含文档）**。

本次 HDR 更新只占最后一层：

1. **FP16 scRGB 的帧读回**：64×4 存活采样把 4 B/px 写死，fmt10 下 `RowPitch` 小于格式需求，每帧 `Close` 返回 `0x80070057`，整局一帧不出。现按 `bpp_of(fmt)` 计算。
2. **模型看到的线性 HDR**：DLSS-NR 的 LDR 输入必须是 display-referred、感知线性（sRGB/gamma），不能是线性光。本版加了 scRGB 颜色桥：`proxy = sRGB(SoftKnee(scene / white))`，模型输出再 `sRGB^-1 * white`，只把残差叠加回原生 HDR 锚点。
3. **XeSS-FG 的 fmt10 崩溃**：XeSS-FG 不接受 FP16/scRGB，`InitFromSwapChain` 返回 `-4` 后进程会死。本版加 `XeFgFormatGate=auto`：fmt10 不交给它，1× 继续，不崩。

另外，simple panel 增加了 `HDR 白点` 滑条（80–1000 nits，实时，默认 203）。KCD2 的 HDR10 通道是**可选**的、默认关的一字节 quirk，只对精确构建生效。

---

## 我们和 0.6.0 的差别（完整版）

> 0.6.0 原有功能（相机响应、DLSS-G 稳定性、动态模式、路径追踪 workaround、FSR FG、预设、VSync、启动器）仍然保留；下面只列本分支**新增或改动**的部分。逐条源码依据在提交信息与 `docs/` 里，玩家键表见 [`docs/CONTRIBUTED_KEYS.md`](docs/CONTRIBUTED_KEYS.md)。

### 总表

| 子系统 | 0.6.0 原版 | 本分支 `pr/060-xess-fg` | 玩家可见 / 键 | 实测 |
|---|---|---|---|---|
| **向量通道** | 基础路径；provider 标签 / merge / keep 不完整 | BLOCK B：provider 标签、两条绑定路径乘子、merge 规则、keep 半侧；`[R78]` 补回 5 个字段 | `MVec=3`、`MVecFunnel`、`MVecContract` | `scale=(1.000,1.000)`、约 45% carried、`[R139b] src=ngx`、`bound-fresh + bound-keep = bound` |
| **深度通道** | 没有完整的 depth lane | BLOCK C：`same_family` 接受 DXGI 19/20/21 的 8B depth+stencil 里的 4B 平面；四层网；`[R376b]` 逐门拒绝 | `Depth=1`、`DepthTransport=3/1`、`DepthContract`、`DepthFunnel` | `[R376] copied 962/1200`、`[R63] 100%`、`[R801] decisions=1200` |
| **游戏自带 FG** | `SignalAt` 只解析 0/1/2 | BLOCK E：`SignalAt=3` 条件门；游戏 FG 活跃走 effects-time，否则 finish_present；`StopReset` | `SignalAt=3` | `[R141o] CONDITIONAL`、`game_fg_active=1`、`[R63] 100%` |
| **深度保持 DF-11** | 门在、`tex_depth_keep` 资源从未创建（机制是死的） | 创建/释放 + `[R809c]` 仪表；`DepthCarry=1` | `DepthCarry` | `[R809c] kept/used/stale`、`[R811b] src=carried` |
| **窗口 / 鼠标 / 前台** | 没有 Magpie 命中穿透 / 前台跟随 | BLOCK F：分层窗口、`DispHitThrough`、`DispFollow`、`Ctrl+Alt+F6` peek、`[FG1]` 归还前台 | `DispHitThrough=1`、`DispFollow`、`DispClickThrough=0` | `[MP3] HIT-THROUGH`、`[R455]`、`[FG1] equal=1` |
| **面板 / HUD / T5** | 面板未覆盖新增键；T5 每帧刷屏 | BLOCK G：6 处替换、73 行、零 unknown；T5 23/局；`FgHud` 帧率 HUD | `PanelSimple=1`、`FgHud` | `[R330] 73 row(s)`；T5 10,804 → 23 |
| **实时倍率 / 开关** | 只有部分倍率热切；FG on/off 没搬 | on/off 热切、2x–6x、`[GROW]`/`[SHRINK]` 按需扩/释放 | `FGLive`、`XeFGFrames`、`XeFGMaxInterp` | `[R372]` 3x 生效；`[R341]` grow/shrink MB |
| **XeSS-FG** | 没有 | 桥自己链上的 Intel FG：handover、2x–6x、tags、SetPresentId、XeLL、五处解锁 | `XeFG=1`、`XeFGHandover=1`、`XeFGGen=1`、`XeFGUnlock=3`、`XeFGFrames`、`XeFGMaxInterp=5`、`XeFGSceneThreshold=0.7`、`XeFGGapResetMs=100` | 5× PBZ：4.95× PresentMon、p50 6.068 ms、14,336 calls 0 warning/0 error |
| **深度链路修复** | n/a | lane 格式只认 tap；tag 取公共子区域；小源接受；删 `XeFGGuideCrop`/`DepthCapacity` | 无新键 | PBZ `size-rejected=0`、RE4 5× 不变、零 `PRESENT HOLE` |
| **R301 适配器** | 克隆显示适配器会让 T2 拒绝武装 | 用内核 PCI 地址（`D3DKMT_ADAPTERADDRESS`）区分真卡/克隆，不再用输出数；162 行单测 | 无 | 虚拟显示器在场时不再拒绝 |
| **FgCutReset / HWS** | 无 | 标题 history reset 上升沿并入 `DLSSG.Reset`；HWS 只读诊断 | `FgCutReset=1` | `[R341]` resets 计数、`HWS ON/OFF` |
| **HDR scRGB** | 只跟随游戏 HDR；fmt10 读回/pitch 坏；模型吃线性光 | 64×4 pitch、sRGB+SoftKnee 桥、auto `NrHdrScrgb`/gate、白点面板、KCD2 HDR10 quirk | `NrHdrScrgb=auto`、`NrHdrWhiteNits=203`、`XeFgFormatGate=auto`、`Kcd2Hdr10=0/1` | KCD2 scRGB NR、RE4 HDR10+FG、KCD2 HDR10+FG |

### XeSS-FG：本分支最大的新增

- **位置**：`src/xess_fg.cpp` / `xess_fg.hpp`。在桥自己的窗口链上 `InitFromSwapChain`；按 Intel 指南逐帧 tag depth / mvec / back-buffer / constants；Present 前 `SetPresentId`；六颗 XeLL 标记；五处解锁表（来自 Coldwood1026 / OptiScaler 的已知表）。
- **范围**：2x–6x，面板一行 off / 2x / 3x / 4x / 5x / 6x；`XeFGMaxInterp=5` 是 baked ceiling，`XeFGFrames` 是当前档；两个阈值 `XeFGSceneThreshold=0.7`、`XeFGGapResetMs=100` 成键，并在 GATE 行打印实际值。
- **硬限制 `DcompOverlay=0`**：XeSS-FG 需要真实 HWND。`DcompOverlay=1` 的合成链没有 HWND，`InitFromSwapChain` 返回 `-18`，约 9 ms 后进程死；所以 `XeFG=1` 时不能用 `DcompOverlay=1`。`DcompOverlay=0` 是独立翻转链，也是 VRR / G-Sync 的路径。
- **实测**：PBZ 5×，12,544 presents（游戏链 2,535，PresentMon 4.95×），interval p50 6.068 ms，14,336 次 provider 调用 0 warning / 0 error，`framesPresented=5`。
- **未解决 / 未测**：4×/40fps 的高负载切换会掉帧（占空比 100%，预算问题）；5×/30fps 有余量。6× 只做进去了，没测（KCD2 锁 30fps → 180 > 165Hz）。这条不承诺“任何场景都丝滑”。

### 向量、深度、游戏自带 FG、深度保持

- **向量**：provider 标签 `[R139b] src=ngx`；`[R78]` 补回 5 个字段；merge / keep 规则；`scale=(1.000,1.000)`、约 45% carried、`bound-fresh + bound-keep = bound`。
- **深度**：`same_family` 扩表（DXGI 19/20/21 的 8B depth+stencil 里的 4B 平面）；`DepthFunnel` / `DepthFollowContract` 四层网；`[R376b]` 把拒绝按门拆开；`[R376] copied 962/1200`、`[R63] 100%`、`[R801] decisions=1200`。
- **游戏自带 FG**：`SignalAt=3` 条件门——游戏 FG 活跃走 effects-time，不活跃走 finish_present；`[R141o]` 宣告，`game_fg_active=1`；`StopReset` 随包。
- **深度保持 DF-11**：`DepthCarry=1` 创建/释放 `tex_depth_keep`；`[R809c] kept/used/stale`、`[R811b] src=carried`。此前门在、资源没创建，日志宣布了但机制没跑——本分支补上了。
- **深度链路修复**：lane 格式只认 tap（不跟声明的 depth+stencil 格式），tag 取 depth/mvec 的 min 公共子区域，比 lane 小的源也接受；删除了只活一天的 `XeFGGuideCrop` / `DepthCapacity`。

### 窗口、面板、实时倍率

- **窗口 / 鼠标 / 前台**：Magpie 命中穿透分层窗口（`WS_EX_LAYERED | NOREDIRECTIONBITMAP | NOACTIVATE | TOOLWINDOW | TRANSPARENT`）；`DispHitThrough=1` 默认，鼠标原生落到游戏；`DispFollow` 前台跟随；`Ctrl+Alt+F6` peek；`[FG1]` 显示后归还前台。
- **面板 / HUD / T5**：面板适配 0.6.0 的 6 处替换，`[R330] 73 row(s)` 且零 unknown-id；T5 从 10,804 条/局回到 23 条；`FgHud` 帧率 HUD 在渲染路径之外。
- **实时开关 / 倍率**：FG on/off 热切（不换链、不重新 arm）；2x–6x 热切；`[GROW]` / `[SHRINK]` 按需扩中间帧纹理、降档释放显存，`[R341]` 打印加减 MB。
- **`DcompOverlay` 的两面**：`=0` 有独立翻转链 / VRR，但有一个桥窗口；`=1` 没有桥窗口，但 XeSS-FG 不能 handover（`-18` 崩）。要 FG 就选 0。

### R301 适配器选择

克隆显示适配器的 PCI 地址是 `FFFFFFFF:FFFF:FFFF`；本分支用 `D3DKMT_ADAPTERADDRESS` 的内核 PCI 地址区分真卡与克隆，不再用“输出数”这种会被克隆骗过的判据。虚拟显示器在场时不再让 T2 拒绝武装；纯策略 + 162 行单测 + 实机验证。详见 [`docs/R301_ADAPTER_SELECTION.md`](docs/R301_ADAPTER_SELECTION.md)。

### FgCutReset 与 HWS 诊断

- `FgCutReset=1`：标题自己的 `Reset`（cut、teleport、分辨率变化）按**上升沿**并入 `DLSSG.Reset`，一次上升沿只发一次；默认关；`[R341]` 打印实际发送次数。
- `[R341] HWS`：读 `HwSchMode`，在日志里打印 ON/OFF。DLSS-G 指南要求 HWS；本项只读诊断，不改系统设置。

### HDR（本次）

0.6.0 只“跟随游戏 HDR”；本分支修了 fmt10 的读回/pitch、加了 scRGB 的颜色桥与 auto 键、白点面板，以及 KCD2 的可选 HDR10 quirk。详细矩阵见下一节，完整技术说明见 [`docs/HDR_20261205_ZH.md`](docs/HDR_20261205_ZH.md)。

### 从 0.6.0 / 旧分支升级

- 旧 `mgpu.ini` 可以直接用；新键缺省是 `auto` 或关（`NrHdrScrgb` / `XeFgFormatGate` 不写 = `auto`）。
- 要 XeSS-FG：`XeFG=1` + `DcompOverlay=0`；`XeFGMaxInterp=5` 允许面板切到 6x，但 6x 未测。
- 要 scRGB NR：`NrHdrScrgb=auto`（缺省）即可；白点默认 203。
- 要 KCD2 HDR10 + FG：`Kcd2Hdr10=1`（只对精确 `WHGame.dll` 生效；默认关）。
- 0.6.0 原有功能仍在；本分支是增量，不是重写。

---

## HDR 支持矩阵

| 游戏输出 | NR（颜色桥） | XeSS 帧生成 | 说明 |
|---|---|---|---|
| **SDR**（`fmt28` 等） | 不需要桥，正常 | 可用 | 旧路径；本次未改 |
| **HDR10**（`fmt24`，`R10G10B10A2` / PQ） | 不需要桥；模型直接吃 PQ 码值 | **可用** | RE4 已验证；这是 HDR + FG 的推荐路径 |
| **scRGB 线性 HDR**（`fmt10`，FP16） | **可用**（自动颜色桥） | **不可用** | XeSS-FG 只支持 HDR10；gate 自动退回 1× |
| **scRGB + 游戏自带 HDR10 通道**（如 KCD2 `r_HDRPipeline=2`） | 输出变 `fmt24`，桥自动关 | **可用** | KCD2 需 `Kcd2Hdr10=1`（精确版本的内存 quirk） |
| **scRGB + 没有 HDR10 通道** | 可用 | 不可用 | 只能 HDR 无 FG，或 SDR 有 FG |

**判断游戏走哪条路**：看日志 `[P9.0] … dxgi=`。`10` = scRGB FP16；`24` = HDR10；`28` = SDR。不要凭游戏菜单猜。

---

## 2026-12-05 HDR 更新内容

> 这一节只讲 HDR；`pr/060-xess-fg` 相对 0.6.0 的完整差异（XeSS-FG、向量/深度、窗口/面板、R301 等）见上一节。

### 1. scRGB 线性 HDR 的颜色桥（NR 能跑）

- 键：`NrHdrScrgb=auto`（缺省/`auto`：`fmt10` 自动开，其它格式自动关；`1` 显式开；`0` 显式关）。
- 白点：`NrHdrWhiteNits=203`（BT.2408 的 SDR 参考白；`203/80 = 2.5375`）。`80` 只是 scRGB 的单位，等于“不做白点缩放”，保留为诊断值。
- 路径：`proxy = sRGB(SoftKnee(max(scene,0) / white))`；模型在 proxy 上工作；输出 `SrgbToLinear(proxy) * white`，只把残差叠回原生 HDR 锚点。
- 只在 `NRScale < 1`（NRS 路）且 `fmt10` 时启动；`NRScale=1` 的 `nr16` 路不在本补丁范围。
- 面板：`HDR 白点` 滑条，实时改 `NrHdrWhiteNits`，下一帧生效，不重建 feature。

### 2. XeSS-FG 格式门自动（不崩）

- 键：`XeFgFormatGate=auto`（缺省/`auto`：`fmt10` 自动不接管；`1` 显式；`0` 是旧的崩溃行为，只作对照）。
- `fmt10 + XeFG=1`：`[MGPU][XFG] format 10 is FP16/scRGB … handover NOT armed (XeFgFormatGate=auto). The stream stays 1x.` 不崩。
- `fmt24/28`：不受影响，照常 handover。

### 3. KCD2 可选 HDR10 通道（默认关）

KCD2 的 HDR 默认走 scRGB（`dxgi=10`）；它自己也有一条 HDR10 管线（`r_HDRPipeline=2`），但玩家菜单不开放，而且 `r_HDROutput` 回调会在应用保存的 HDR 设置后把 `user.cfg` 里的 2 覆盖回 1。本版提供：

```ini
Kcd2Hdr10=0   ; 默认关。KCD2 HDR10 + XeSS-FG 才设 1。
```

`=1` 时，在 `DllMain` 最早时机校验 `WHGame.dll`：

- PE `timestamp = 0x6A350E20`、`SizeOfImage = 0x05B2D000`；
- RVA `0x1DEC4C0` 的 **175 字节** `r_HDROutput` 回调完全匹配；
- 把回调里 `+0x80` 的 `mov edx,1` 改成 `mov edx,2`。

**只改内存 1 字节，不改文件；重启即恢复。** 签名不匹配就只打日志、不动游戏。它只对这一个 KCD2 构建有效；游戏更新后请重新核对，不要盲目开。

### 4. 面板与自动识别

- `NrHdrScrgb` / `XeFgFormatGate` 都可以不写，默认 `auto`；普通玩家不需要研究键。
- 面板 `HDR 白点` 只在 scRGB 桥实际启用时可调；fmt24 下显示 “HDR colour bridge off (not scRGB, or NrHdrScrgb=0)”。

### 5. 实测（2026-12-05）

| 场景 | 结果 |
|---|---|
| KCD2 SDR（A 基线） | `dxgi=28`、54 条 `[SEAL] fmt28`、`[NRHDR]/[HDRD]` 0；通过 |
| KCD2 HDR scRGB + NR（C1/D） | `dxgi=10`、`[NRHDR] ON (auto)`、`[HDRD] 0`；无大块色斑、可玩；80/203 肉眼无差别，默认 203 |
| KCD2 HDR scRGB + `XeFG=1` + auto gate（E） | `[XFG] … handover NOT armed (auto)`、无 `-4`、无崩溃；1× |
| RE4 HDR10（fmt24） | `dxgi=24`、`[NRHDR] auto: format 24 off`、`[XFG][HO] HANDOVER LIVE`、60 条 `[SEAL] fmt24`；通过 |
| KCD2 HDR10 quirk + XeSS-FG（J） | `[KCD2HDR] APPLIED`、`dxgi=24`、`HANDOVER LIVE fmt 24`、64 条 `[SEAL] fmt24`；通过 |

> 以上只覆盖本机测试过的 KCD2 与 RE4，不代表所有 HDR 游戏。换游戏/换驱动/换构建都要先看 `[P9.0] dxgi=`。

---

## 安装

1. 准备一个**启用 add-on** 的 ReShade（add-on API 20）。本版不提供 ReShade 本体。
2. 把 `nvngx.dll_mgpu_bridge.addon64` 放到游戏的 `.exe` 同目录（与 ReShade 的 `dxgi.dll` 同目录）。
3. 放入 `mgpu.ini`（本版新增键见下）和 `panel_simple.txt`（含 `HDR 白点` 行）。
4. `mgpu\` 目录需要 `nvngx_dlssnr.dll`、`libxess_fg.dll`、`libxell.dll`。这些运行库有各自的许可，**不随本仓库/Release 重新分发**；请从你已有的安装或官方 SDK 获取。
5. 启动游戏，确认 `ReShade.log` 出现 `[MGPU][R141]` 与 `[MGPU][R141n]`。

**本版不修改游戏文件。** 唯一的例外是 KCD2 的可选 `Kcd2Hdr10=1`：它在内存里改 `WHGame.dll` 一个字节，默认关，重启恢复。

### 最小 `mgpu.ini` 片段

```ini
; ---- scRGB 线性 HDR ----
NrHdrScrgb=auto        ; 缺省/auto：fmt10 开，fmt24/28 关
NrHdrWhiteNits=203     ; BT.2408 参考白；80 = scene/1.0（诊断）

; ---- XeSS-FG（要帧生成才开）----
XeFG=1
XeFGHandover=1
XeFGGen=1
XeFGUnlock=3
XeFGMaxInterp=5        ; baked ceiling：面板可切到 6x
XeFGFrames=1           ; 当前档：1 = 2x（保守起点；面板可热切）
DcompOverlay=0         ; **XeSS-FG 必须 0**；=1 会 -18 崩
XeFGSceneThreshold=0.7
XeFGGapResetMs=100

; ---- 格式门 / KCD2 ----
XeFgFormatGate=auto    ; fmt10 自动不接管（1×）；fmt24/28 照常
Kcd2Hdr10=0            ; 仅 KCD2 HDR10 + XeSS-FG 设 1
```

`NrHdrScrgb` / `XeFgFormatGate` 不写也等于 `auto`；写 `0` 才是显式关。旧 ini 没有这些键也能直接升级。**不要同时开 `DcompOverlay=1` 和 `XeFG=1`**：XeSS-FG 需要真实 HWND，合成链没有 HWND，`InitFromSwapChain` 会返回 `-18`，约 9 ms 后进程死。

---

## 使用 / 排查

| 日志行 | 含义 |
|---|---|
| `[MGPU][R141n] DISK IDENTITY: <bytes> …` | 实际加载的 addon 身份；先核它 |
| `[MGPU][P9.0] … dxgi=10/24/28` | 游戏输出格式：10=scRGB，24=HDR10，28=SDR |
| `[MGPU][R139b] src=ngx` / `[R78] scale=(1.000,1.000)` | 向量通道在用游戏声明的向量 |
| `[MGPU][R376] … copied …` / `[R376b] depth refusals by door` | 深度通道拷贝/逐门拒绝 |
| `[MGPU][R809c] DEPTH CARRY` | DF-11 深度保持生效（kept/used/stale） |
| `[MGPU][R141o] SignalAt=3 CONDITIONAL` | 游戏自带 FG 的条件信号门 |
| `[MGPU][NRHDR] COLOUR BRIDGE ON … (NrHdrScrgb=auto)` | scRGB 颜色桥已启用 |
| `[MGPU][NRHDR] auto: format 24 … off` | fmt24 不需要桥，自动关（正常） |
| `[MGPU][XFG] GATE 5/5 …` | XeSS-FG 适配器/库/pipeline 通过 |
| `[MGPU][XFG] format 10 … handover NOT armed (XeFgFormatGate=auto)` | fmt10 + XeSS-FG 被安全挡下，1×，不崩 |
| `[MGPU][XFG][HO] HANDOVER LIVE … fmt 24` | XeSS-FG 已在 HDR10 链上接管 |
| `[MGPU][KCD2HDR] HDR10 quirk APPLIED` | KCD2 一字节 quirk 已命中 |
| `[MGPU][KCD2HDR] … not the expected build / 175-byte callback does not match` | KCD2 版本不匹配，未改游戏 |
| `[MGPU][HDRD] RECORDING FAILED …` | FP16 读回/pitch 问题；本版应不再出现 |

**XeSS-FG 出问题先看**：`[XFG] GATE 1/5 … 5/5` 是否全过；`DcompOverlay` 是否为 0；`[XFG][HO] HANDOVER LIVE` 是否出现；`-18` / `0x24` 就是合成链没有 HWND 的签名。**scRGB 游戏想开 FG**：先看 `[P9.0] dxgi=`。如果是 10，且游戏没有 HDR10 通道，就不要期待 FG；`XeFgFormatGate=auto` 会保证不崩，但只有 1×。不要 patch `libxess_fg.dll` 的格式检查。

---

## 构建

需要 Windows、CMake、Visual Studio（MSVC，x64）。ReShade 头文件由构建脚本按 `VENDOR_LOCK.md` 固定版本获取；Intel XeSS-FG SDK 头文件因许可不能提交，需自行放入 `third_party/xess_fg/`。

```powershell
cmake -S . -B build -G "Visual Studio 18 2026" -A x64
cmake --build build --config Release --target mgpu_bridge
ctest --test-dir build -C Release   # 9/9
```

输出：`build/mgpu_bridge.addon64`。本版实测构建身份：

```text
2,001,408 B
SHA-256 BFB917AF00E567FFA3BF5B4E247ED1797450C52D479018DF32FF93F57C11EC52
2026-12-27 17:16:13
```

不提交 `build/`、`ext/`、`third_party/xess_fg/*.h`（见 `.gitignore`）。

---

## 已知限制

- **Feeder 画质**低于原生（向量/深度是算出来的），帧生成果冻感更明显；**用 Feeder 的老游戏建议只开 2x**（`XeFGFrames=1`）。
- **BO3 4K 是已知性能问题**：Feeder 链路正常；17:20 BFB917AF 局 R87 从 24.84% 爬到 92.78%@4502（累计仍在升，末 300 帧约 97.3%）、DMA 9.60–9.99ms；17:14 A7AC 重绑后 98.07–98.08%；04:32 同代构建 99.85%。4K 重负载下掉对齐未解决，建议先 2x。
- **GTA6 LMB / vodka 锁帧提醒**：用桥的帧生成时**不要用启动器自带锁帧，最好完全不锁帧**（LMB：`lmb.toml [display] frame_rate=0`）。vodka 版旧版跑通；**更新后的架构未在 vodka 上实测**，想试先备份。
- **本版实跑范围**：只在这六款上验证过；最终 BFB917AF 上目前只跑了 RE4、BO3；CP2077/FF7/只狼/GTA6（LMB）已更新到 BFB917AF + feed preset、待复跑；vodka 未测。
- **HDR + XeSS-FG 只支持 HDR10**，这是 DLSS/XeSS 开发者指南的格式契约，不是本项目的门控选择。
- **scRGB 线性 HDR 只能保证 NR**；要 FG 必须找游戏自己的 HDR10 通道，或放弃 HDR。
- KCD2 的 `Kcd2Hdr10=1` 只对 `WHGame.dll` `0x6A350E20 / 0x05B2D000` 且 175 字节回调匹配的构建有效；游戏更新后可能失效（会安全跳过，不会硬改）。
- 颜色桥只在 `NRScale < 1` 的 NRS 路生效；`NRScale=1` 的 `nr16` 路未接。
- **XeSS-FG 必须 `DcompOverlay=0`**：`DcompOverlay=1` 的合成链没有 HWND，`InitFromSwapChain` 返回 `-18`，约 9 ms 后进程死；独占全屏也不支持，请用无边框窗口。
- **6x 只做进去了，没测**（KCD2 锁 30fps，30×6=180 > 165Hz）；`XeFGMaxInterp=5` 是 baked ceiling，面板 2x–6x。
- **4x/40fps 的高负载切换会掉帧**：是 Present 预算问题（占空比 100%），未解；5x/30fps 有余量。不要把它宣传成“任何场景都丝滑”。
- 向量/深度通道已在本轮六款上实测；其它标题需要自己看 `[R63]`/`[R376]`/`[R78]`。
- `DepthTransport=3` 需要游戏自己的 DLSS 表；RE4 没有 DLSS，用 `DepthTransport=1`（output size）。
- `FgCutReset` 默认关；它只对“标题自己声明 Reset”的路径生效，不改变帧号 gap 规则。
- R301 只处理“克隆显示适配器”这一类；换卡/换驱动仍需重新核对适配器。
- 只在 KCD2（SDR / scRGB / HDR10）和 RE4（HDR10）上实测 HDR；其它游戏需自行验证。
- 研究/实验代码，不提供商业支持；在线游戏/反作弊环境请自行评估风险。

---

## 版本与文档

- 变更记录：[`CHANGELOG.md`](CHANGELOG.md)
- 本次更新（人话版）：[`docs/UPDATE_20261227_ZH.md`](docs/UPDATE_20261227_ZH.md)（英文：[`docs/UPDATE_20261227_EN.md`](docs/UPDATE_20261227_EN.md)）
- 本次 HDR 技术说明：[`docs/HDR_20261205_ZH.md`](docs/HDR_20261205_ZH.md)
- 深度链路计划/账本：[`docs/20261202_depth_lane_PLAN_ZH.md`](docs/20261202_depth_lane_PLAN_ZH.md)、[`docs/20261202_depth_lane_LEDGER_ZH.md`](docs/20261202_depth_lane_LEDGER_ZH.md)
- R301 适配器选择：[`docs/R301_ADAPTER_SELECTION.md`](docs/R301_ADAPTER_SELECTION.md)
- 玩家键表：[`docs/CONTRIBUTED_KEYS.md`](docs/CONTRIBUTED_KEYS.md)
- 原项目文档（英文）：`ARCHITECTURE.md`、`METHOD.md`、`RESULTS.md`、`VENDOR_LOCK.md`
- Release：<https://github.com/NO1950/Neural-coprocessor/releases>

## 致谢与许可

- 原项目与 0.6.0 代码：**Marcelo Guibout**（`maohgad-web/Neural-coprocessor`），MIT License。
- XeSS-FG 的五处解锁表参考 Coldwood1026 / OptiScaler；DLSS-NR 的 HDR 颜色桥、HDR10 格式边界参考 OptiScaler 的 DLSS-NR HDR 实现与 KCD2 HDR10 quirk（具体出处见 `THIRD_PARTY.md` 与源码注释）。
- 本分支的向量/深度通道、窗口/面板、XeSS-FG、HDR 修复、KCD2 quirk、中文文档：**NO1950**。
- 与 NVIDIA / Intel 无隶属关系；DLSS、XeSS 是其各自所有者的商标。

MIT License，见 [`LICENSE`](LICENSE)。

---
