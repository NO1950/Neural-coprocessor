# 显卡选择接口：默认自动，launcher 可显式 opt-in

状态：实现于 `src/adapter_selection.{hpp,cpp}`（纯策略）与 `src/adapter.cpp`（KMT/DXGI 取证与文件读取）。  
适用：MGPU Bridge `clean-060` 的 D3D12/D3D11 入口；NR 后端当前是 NVIDIA DLSS NR。

**渲染卡厂商不是准入条件。** 主卡是 NVIDIA、AMD 还是 Intel，只由“游戏实际 D3D 设备是否在它上面、ReShade 和对应契约钩子是否能看见它”决定；AMD 主卡渲染、NVIDIA 副卡 NR 是正式形态。`neural_capable` 描述的是**当前 NR 后端需要什么卡**，不是渲染角色资格。不同游戏用原生 NGX、FFX/FSR2、DX11/TAA/LUMA 或 RE Scene 声明，是选卡下方各契约provider的事；选卡层不认某一种契约，也不按 CP2077 的形状裁剪别的入口。

## 1 默认路径

没有 `mgpu.selection.ini`，或文件内 `Override=0`：

1. 以 swapchain（D3D11 入口为设备 LUID）所属的真实游戏设备为渲染卡；`init_device` 只是临时值，不授权选择。
2. 游戏卡必须非软件，并由 `D3DKMT_ADAPTERADDRESS` **正面证明**有 PCI BDF。查询失败（unknown）不是物理卡；全 1 哨兵（虚拟显示克隆）也不是。
3. 在其余表项中只数：非软件、NVIDIA、有正面 PCI BDF、且 BDF 不等于渲染卡。恰有一张就作为 NR 卡；零张或多张都拒绝。
4. 不按显示器、屏线、活动输出、输出数量、显卡名、SubSysId、显存、枚举序号或旧钉卡键选卡。显示输出计数仅留在诊断日志，不参与策略。

自动路径不会猜。三张独立 NVIDIA 时，若游戏占一张、另两张都能做 NR，自动拒绝并打印两条候选的 BDF；由用户/启动器显式选择。

## 2 launcher 接口

启动器在游戏进程启动前，把下面这个独立的小文件原子写到 `mgpu.ini` 所在目录（replacement add-on 旁）。它不是调优配置，避免启动器解析或重写 `mgpu.ini`。

文件名：`mgpu.selection.ini`

```ini
Override=1
NRBus=2:0:0
RenderBus=1:0:0
```

| 键 | 必需 | 含义 |
|---|---|---|
| `Override` | 有文件时若写了选卡键则必需 | `0`＝关闭，自动；`1`＝手动选择。其他值视为配置错误并拒绝。 |
| `NRBus` | `Override=1` 时必需 | 要放到 NR 角色上的适配器，十进制 `bus:device:function`，与日志 `bus=2:0:0` 一致。 |
| `RenderBus` | 否 | launcher 预期游戏当前实际渲染用的卡，同一格式。提供时只做**一致性核对**；不等则拒绝。本接口不改变游戏用哪张卡渲染，启动器要先用系统 GPU 偏好/对应启动方式把游戏钉到它。 |

- 手动路径仍要求真实渲染卡有实体证明、目标卡是另一张有实体证明的 NVIDIA；不能用它选克隆、核显、软件适配器或与渲染相同的物理卡。
- 明确写了 `Override=1` 而 BDF 未命中、重复命中、格式错或 `RenderBus` 不符：**拒绝，不回退自动**。
- 文件缺失/仅注释，或 `Override=0`：走自动。`Override=0` 时残留的 `RenderBus/NRBus` 不生效，并发出一次警告。
- 旧 `mgpu.ini` 的 `BridgeAdapterLuid/SubSys/NameContains` 与 `Display=` 不参与本选卡；写它们不会开启手动模式。
- LUID 每次启动可变，**不放进接口**；BDF 是本次开机/硬件拓扑下的物理位置。换槽后以新候选表为准。
- 文件有 4 KiB 上限；解析与注释/BOM 规则复用 `mgpu_ini_parser.hpp` 的整行 `key=value` 语法。

接口的代码形状是 `mgpu::adapter::selection_override`，作为可选参数传给 `choose_adapter(...)`。默认构造 `enabled=false`；launcher 只通过上述文件契约传值，不需要注入游戏进程或调用其导出的函数。

## 3 返回／日志

- `[MGPU][T2p] launcher override absent ... -> automatic selection`
- `[MGPU][T2p] launcher override DISABLED (Override=0) -> automatic selection`
- `[MGPU][T2p] launcher override ACTIVE: RenderBus=1:0:0 NRBus=2:0:0`
- `[MGPU][T2p] render adapter[...] ... software=no pci=verified bus=1:0:0`：渲染卡也要有这一行。
- `[MGPU][T2c] nr candidate adapter[...] ... pci=verified|absent|unknown bus=... eligible=YES|NO`
- `[MGPU][T2p] decision=automatic|manual selected=adapter[...] ... nr_candidates=N nr_matches=M`
- 否则 `[MGPU][T2p] decision=none refused=<原因> ...`。拒绝后 T3 不会建副卡设备。

## 4 范围与限制

- 这是选“渲染实测卡 + 副卡 NR 角色”的接口，不是显示布置接口，也不把 2RadeonNR 改成 MGPU 的 NR 后端。
- 三张都是 NVIDIA：自动会因两个 NR 候选拒绝；`Override=1`＋`NRBus` 可选定其中一个。第三张不参与，除非它正是选定卡。
- 三张里夹一张非 NVIDIA：它不进入 NR 候选唯一数，但要当 NR 不能被选中；可作实际渲染卡（仅物理证明通过），是否支持该后端属于后续/其他验证。
- KMT 对外提供 PCI 地址是这里“真实卡”的证据边界，不是防伪造驱动的安全认证；实测虚拟显示克隆没有这个地址。
- 本次只改选卡决策与接口；不改字段识别、抓取、发布、运输、NR/NRS、XeFG 或呈现。
- 实机验收截至 2026-12-23：CP2077、双 NVIDIA、虚拟克隆在场，自动与 `Override=1` 手动两条路径都通过（后者 `decision=manual`、选中 2:0:0、Init/CreateFeature Success、0 ERROR）。A 主 N 副及 DX11/FSR2/TAA 的选卡通用性由同一 LUID/BDF 入口与纯策略用例覆盖（非 NVIDIA 实体渲染卡可被接受）；本次没有这些硬件/标题上的新实机读数，不能把 CP2077 的结果冒充它们的结果。
