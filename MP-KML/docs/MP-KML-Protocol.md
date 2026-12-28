# MP-KML 泰州科美伦三自由度平台接入说明

版本: v1.0.2 | 日期: 2026-12-02 | 统一协议: motion-channel-v1

厂商原始协议见 [科美伦三自由度平台协议.md](科美伦三自由度平台协议.md)。

## 1. 平台与协议

科美伦平台是一个三自由度动感平台（Pitch / Roll / Heave），使用两条独立 TCP 链路和 ASCII 文本帧。

| 项 | 内容 |
|---|---|
| 平台控制程序接收端口 | 9601（游戏 → 平台，发指令） |
| 游戏程序接收端口 | 9600（平台 → 游戏，收状态） |
| 发送间隔 | 100 ms / 10 Hz，双向同节拍 |
| 数据格式 | ASCII，一帧一行，`\r\n` 结尾，≤64 字节 |

### 1.1 帧格式

```text
:指令码,参数1,参数2,参数3\r\n
```

- 半角冒号开头，半角逗号分隔，参数为十进制数字，可带负号和小数点。
- 角度 `P/R` 必须固定 2 位小数，四舍五入，不足补零。
- 位移 `Z/h1~h3` 建议 1 位小数，接收端兼容整数写法。
- 发送端禁止 `+2.00`、`2.00e0`、`2,00`、`2.00°`。

### 1.2 指令

| 指令 | 方向 | 格式 | 说明 |
|---|---|---|---|
| `A0` | 游戏 → 平台 | `:A0,<P>,<R>,<Z>\r\n` | 角度模式。P/R ∈ [-10,10]°，Z ∈ [-100,100] mm（实际见 §1.3） |
| `A1` | 游戏 → 平台 | `:A1,<h1>,<h2>,<h3>\r\n` | 三缸位置模式，0~100 mm，用于复位/测试 |
| `B0` | 平台 → 游戏 | `:B0,<h1>,<h2>,<h3>\r\n` | 三缸实际行程，10 Hz |

样例：

```text
:A0,2.00,-1.50,30.0
:A1,50.0,50.0,50.0
:B0,50.2,49.8,50.1
```

### 1.3 Z 量程说明（重要）

厂商文档同时写了：

- `A0 Z` 范围 `-100 ~ +100 mm`；
- 三缸总行程 100 mm，中位 50 mm。

两者互相矛盾：中位 50 mm 时，实际最多只能升/降 ±50 mm。插件默认 `lim_z=50`，避免在 `Z=100` 时把三缸推到 `150 mm` 的机械极限。现场若确认平台内部另有换算，请修改 `config.ini` 的 `lim_z`。

### 1.4 协议没有的能力

以下统一协议能力在厂商协议中不存在，插件**安全忽略且不复用**：

- yaw（偏航）
- duration_ms（执行周期）
- speed_level（速度倍率）
- emergency_stop（软件急停）
- motion_enable（运动使能）
- 设备级 ACK、状态码、故障码

因此：

- `DI[5] fault_active` 只表示**通信/解析故障**，不是平台硬件故障。
- 命令发出后没有设备确认；只能通过 `B0` 观察实际运动。
- **急停必须由硬件安全回路保证**，不能依赖本插件。

## 2. 统一通道映射

### 2.1 DO（`OutputCount = 16`）

| 通道 | 语义 | 处理 |
|---|---|---|
| `DO[0]` | duration_ms | 忽略（协议固定 100 ms） |
| `DO[1]` | pitch | → `A0 P`，限幅 `±lim_pitch`（默认 10°），固定 2 位小数 |
| `DO[2]` | yaw | 不支持，忽略 |
| `DO[3]` | roll | → `A0 R`，限幅 `±lim_roll`（默认 10°），固定 2 位小数 |
| `DO[4]` | x | 不支持，忽略 |
| `DO[5]` | y | 不支持，忽略 |
| `DO[6]` | z | → `A0 Z`，限幅 `±lim_z`（默认 50 mm），1 位小数 |
| `DO[7]` | angle | 不支持，忽略 |
| `DO[8]` | speed_level | 不支持，忽略 |
| `DO[9]` | reset | 上升沿 → `A1` 回中序列 |
| `DO[10]` | emergency_stop | 厂商无命令，忽略；必须走硬件急停 |
| `DO[11]` | motion_enable | 厂商无命令，忽略 |
| `DO[12..15]` | reserved | 忽略 |

插件同时导出 ABI v2：

- `SetDeviceDOF` / `GetDeviceDOF`：float 工程量，保留 0.01° 精度；
- `SetDeviceDO` / `GetDeviceDO`：`short` 镜像，按四舍五入（远离零）投影。

宿主优先使用 float 入口；只有旧消费方才读 `short` 镜像。

### 2.2 DI（`InputCount = 48`）

| 通道 | 名称 | 判据 |
|---|---|---|
| `DI[0]` | system_ready | 命令链路已连接，且（`require_status_feedback=1` 时）`B0` 在线 |
| `DI[4]` | alarm_active | 复位超时等非致命告警 |
| `DI[5]` | fault_active | 连接失败、发送失败、`B0` 超时、连续解析失败 |
| `DI[6]` | homed | 三缸均在 `home ± home_tolerance_mm` |
| `DI[7]` | busy | 正在回中，或检测到三缸运动 |
| `DI[44]` | platform_at_target | 实际三缸平均值与目标 Z 的误差在容差内；未启用几何时只按 Z 判定 |
| `DI[45]` | platform_in_motion | 相邻 `B0` 帧差分超过 `motion_epsilon_mm`，保持 `motion_hold_ms` |
| `DI[46]` | interlock_ok | `status_timeout_ms` 内收到过 `B0` |

### 2.3 AD（`AxisCount = 51`）

| 通道 | 名称 | 说明 |
|---|---|---|
| `AD[5]` | actual_z | `mean(h1,h2,h3) - mean(home)`，整数 mm |
| `AD[48]` | h1 | 1 号缸行程 ×10（0.1 mm 分辨率） |
| `AD[49]` | h2 | 2 号缸行程 ×10 |
| `AD[50]` | h3 | 3 号缸行程 ×10 |

未收到 `B0` 前，以上值为 0；请以 `DI[0]/DI[46]` 判断数据是否有效。

`AD[0] actual_pitch` / `AD[2] actual_roll` 需要三缸几何参数（前缸位置、前后臂长、后缸半距）才能从行程反解。当前版本未启用，避免输出假反馈；现场测量后可作为 P2 扩展。

### 2.4 PluginChannel

| 通道 | 方向 | 用途 |
|---|---|---|
| `in` | 插件→宿主 | 原始 `B0` 行镜像（`emit_in=1` 时） |
| `out` | 宿主→插件 | 原始帧透传，联调用；不更新内部目标状态 |
| `_capabilities` | 双向 | 能力声明 |
| `_event` | 插件→宿主 | `connection.changed`、`motion.state`、`alarm`、`reset.started/completed/timeout` |
| `_rpc.req` / `_rpc.res` | 双向 | `plugin.capabilities`、`kml.state`、`kml.reset`、`kml.position.set` |

`kml.state` 示例：

```json
{
  "deviceIndex": 0,
  "state": "at_target",
  "commandLink": "connected",
  "statusLink": "connected",
  "statusAlive": true,
  "h": [50.0, 50.0, 50.0],
  "z": 0.0,
  "target": { "pitch": 0.0, "roll": 0.0, "z": 0.0 },
  "homed": true,
  "homing": false,
  "inMotion": false,
  "atTarget": true,
  "reset": "completed",
  "feedbackAgeMs": 57,
  "lastSendAgeMs": 56,
  "alarm": false,
  "faults": []
}
```

`kml.position.set` 默认关闭；打开 `enable_direct_position=1` 后可通过 `_rpc.req` 发送 `{"h":[50,50,50]}`。该入口绕过姿态限幅，仅用于联调/检修，写入后 500 ms 内保持 A1，之后恢复 A0。

## 3. 运行时行为

```text
宿主 60/120Hz SetDeviceDO / SetDeviceDOF
  → 只更新目标快照 + 检测 reset 上升沿
  → 发送线程 10Hz: A0 或 A1
  → 状态线程: 监听/连接 9600, 解析 B0
  → DI/AD 由 B0 与链路健康推导
```

- 发送线程按绝对截止时间调度，不随宿主帧率变化；单次落后不补发突发帧。
- `reset_on_open=1` 时，打开设备先进入 `pending`；等命令链路真正连接后才开始回中（只发 A1），三缸到位或超时后恢复 A0。这样可以避免“游戏先启动、平台后启动”时回中在无链路状态下超时。
- 命令链路断开后按 `reconnect_interval_ms` 重连；恢复后继续发送最新目标。
- 状态链路超过 `status_timeout_ms` 没有 B0 → `DI[5]` + `_event.alarm`。
- 关闭设备默认不补发任何帧（`close_action=none`），平台保持最后目标；`close_action=level` 才会补发水平帧。

## 4. 配置

配置路径：`<RuntimeRoot>/Config/MP-KML/config.ini`。

完整字段见 `IOUI/Config/MP-KML/config.ini`。关键项：

| 键 | 默认 | 说明 |
|---|---|---|
| `remote_ip` | `127.0.0.1` | 平台控制程序 IP |
| `command_port` | `9601` | 命令端口 |
| `status_mode` | `server` | `server` 监听 9600；`client` 反向连接 |
| `status_port` | `9600` | 状态端口 |
| `send_interval_ms` | `100` | 发送间隔 |
| `lim_pitch/lim_roll/lim_z` | `10/10/50` | 姿态限幅 |
| `invert_pitch/invert_roll/invert_z` | `0/0/0` | 现场方向校准 |
| `reset_on_open` | `1` | 命令链路连接后自动回中 |
| `reset_home` | `50,50,50` | A1 回中位 |
| `require_status_feedback` | `1` | 无 B0 不报 system_ready |
| `enable_direct_position` | `0` | 允许 RPC 直接写三缸 |
| `close_action` | `none` | 关闭时是否补发水平帧 |

`[device_N]` 可覆盖 `[default]`，用于多实例或不同平台。

## 5. 部署

### 5.1 IOStudio 本地联调部署

插件已在 IOStudio 侧提供：

| 文件 | 用途 |
|---|---|
| `IODevice/IOStudio/Config/IODevice.KML.xml` | 设备表预设（KML-0） |
| `IODevice/IOStudio/Config/Motion/mp_kml_demo.motion` | 3DOF 演示动作 |
| `IODevice/IOStudio/Config/Schemas/mp-kml.schema.json` | 配置界面 |
| `IODevice/scripts/Deploy-MP-KMLToIOStudio.ps1` | 一键部署到 Debug/Release 构建输出 |

```powershell
powershell -ExecutionPolicy Bypass -File IODevice\scripts\Deploy-MP-KMLToIOStudio.ps1
python -m pytest IODevice\scripts\e2e\test_kml_iostudio.py -v
```

测试会启动真实 `IOStudio.exe`，按项目模式加载 `hardware/IODevice.xml`，
播放 `mp_kml_demo.motion`，并用假平台断言 A1/A0 报文。

### 5.2 手工/发布部署

1. 复制 `IOUI-Win64-MP-KML.dll` 到 `<RuntimeRoot>/ExternalLibraries/`。
2. 复制 `Config/MP-KML/` 到 `<RuntimeRoot>/ExternalLibraries/Config/MP-KML/`（Android/产品包模式为 `<RuntimeRoot>/Config/MP-KML/`）。
3. 配置 `IODevice.xml`：

```xml
<Device Name="KML-0" Type="External" DllName="MP-KML" Index="0">
  <Properties>
    <Key Name="OAxis_01" Min="-10" Max="10" SlewRate="20" />
    <Key Name="OAxis_03" Min="-10" Max="10" SlewRate="20" />
    <Key Name="OAxis_06" Min="-50" Max="50" SlewRate="50" />
    <Key Name="OAxis_09" SafeValue="0" SafeStopPolicy="Immediate" />
  </Properties>
  <OAction Name="Pitch" Label="俯仰">
    <Key Name="OAxis_01" />
  </OAction>
  <OAction Name="Roll" Label="横滚">
    <Key Name="OAxis_03" />
  </OAction>
  <OAction Name="Heave" Label="升沉">
    <Key Name="OAxis_06" />
  </OAction>
  <OAction Name="Reset" Label="回中复位">
    <Key Name="OAxis_09" />
  </OAction>
  <Axis Name="ActualZ" Label="实际升沉">
    <Key Name="Axis_05" />
  </Axis>
</Device>
```

4. 若 9600 被占用，`OpenDevice` 会失败并写 `Logs/MP-KML.log`；检查是否已有平台程序或其他实例监听。

### 5.3 连通性快速检查

**10 秒检查（IOStudio 设备页）**

加载 `IODevice.KML.xml` 并启动设备服务后，KML-0 设备页应能看到：

| 指示 | 含义 | 正常表现 |
|---|---|---|
| `SystemReady`（DI[0]） | 命令链路 + B0 反馈均在线 | 绿色/激活 |
| `FeedbackAlive`（DI[46]） | 1s 内收到过 B0 | 绿色/激活 |
| `LinkFault`（DI[5]） | 通信/解析故障 | 灰色/未激活 |
| `Homed`（DI[6]） | 三缸在回中位 | 回中后绿色 |
| `ActualZ` / `Cylinder1..3` | 三缸实际行程 | 有数值，且随平台动作变化 |

如果 `SystemReady` 不亮但 `FeedbackAlive` 亮：命令链路没连上；反过来则是 B0 没回来。
`LinkFault` 只代表通信/解析故障，不是平台硬件故障码。

**1 分钟检查（接口调试）**

IOStudio 菜单 →「接口调试」：

1. 设备选 `KML-0`，订阅通道填 `in`，点击「订阅」；
   正常应持续看到 `:B0,50.0,49.8,50.1` 这样的 10Hz 报文。
2. 发送通道填 `_rpc.req`，内容：

```json
{"requestId":"1","topic":"kml.state","payload":{}}
```

3. 订阅 `_rpc.res`，回复中的 `commandLink`、`statusLink`、`statusAlive`、
   `h`、`faults` 就是当前真实链路状态。

**脱离 IOStudio 的命令行探测**

```powershell
powershell -ExecutionPolicy Bypass -File IODevice\scripts\Test-MP-KMLConnectivity.ps1
```

脚本从 `IOUI/Config/MP-KML/config.ini` 读取 IP/端口，默认不发任何运动指令；
退出码 `0` = 9601 + B0 都正常，`1` = 9601 不通，`2` = 9601 通但没有 B0。
默认会临时监听 9600；如果 IOStudio 已占用 9600，脚本会跳过 B0 监听，
只检查 9601，并提示改看 `FeedbackAlive` 指示灯。

| 现象 | 优先检查 |
|---|---|
| 9601 连接失败 | 平台程序是否启动、IP、防火墙、`remote_ip/command_port` |
| 9601 通但无 B0 | 本机 9600 是否被占用、平台是否连到本机、`status_mode/status_port`、防火墙 |
| `SystemReady=0`、`FeedbackAlive=1` | 命令链路断开；看 `Logs/MP-KML.log` 的 command connect |
| 三缸数值不动 | 平台侧是否收到 A0；用接口调试订阅 `in` 看 B0 是否仍为同一组值 |

### 5.4 平台统一调试台

IOStudio 菜单「调试 → 平台统一调试台」提供一张基于 motion-channel-v1 标准通道的
统一操作面板（KML / NJLJ / FXK / MP-YDL 等平台共用同一套壳）。窗口左侧是设备列表，
右侧是选中设备的独立面板：

- 安全确认与实时下发开关；
- 连通性指示：`SystemReady`、`FeedbackAlive`、`LinkFault`、`Homed`；
- 实时反馈：`actual_z` 与三缸 `h1..h3`；
- 姿态摇杆：横向 Roll、纵向 Pitch，拖拽直接写入轴值；
- Pitch / Roll / Z 滑杆与「精确输入」区；
- 等轴测三缸平台：标注 1 前缸 / 2 后左缸 / 3 后右缸，平台面随三缸高度倾斜；
  有反馈时实线=实际、虚线=目标，无反馈时按目标姿态预览；
- 「下发姿态」「水平 (0/0/0)」「回中复位 (OAxis_09)」；
- 快捷测试固定栏：俯仰 ±2°、横滚 ±1.5°、升沉 ±30 mm；
- 操作与反馈日志、安全与约束说明。

KML 插件在 `_capabilities.motion.ui` 中声明了 3 个轴、回中命令和
DI/AD 反馈，因此面板会按清单生成；没有 `motion.ui` 的旧插件走 IOStudio
内置回退。完整契约见 [动感平台通用测试台.md](../../../docs/动感平台通用测试台.md)。

未勾选“已确认平台周围安全”时，所有动作按钮禁用。该面板会真实驱动平台，
只用于调试/检修，不替代项目的安全流程和正式编排。

## 6. 日志与排错

日志：`<RuntimeRoot>/Logs/MP-KML.log`，级别用 `IOUI_LOG_LEVEL=debug|info|warn|error|off` 调整。

常见现象：

| 现象 | 排查 |
|---|---|
| `DI[0]=0` 但命令帧在发 | 状态链路没连上或 B0 超时；检查 9600 端口/防火墙/`status_mode` |
| 有 A1 没有 A0 | 回中未完成或超时；看 `reset` 字段与 `reset_timeout` 告警 |
| A0 一直是 0 | 宿主没写 `OAxis_01/03/06`，或没有调用 `DOImmediate`/输出刷新 |
| Z 只能到 50 | 厂商规格与实际缸行程冲突，默认限幅 50，确认后再改 `lim_z` |
| `DI[5]=1` | 看日志中的 command/status 连接与解析错误 |

## 7. 测试

- 自动化链路测试：`IODevice/scripts/e2e/test_kml_link.py`（假平台 + IODevice C Wrapper）
- IOStudio 整链路：`IODevice/scripts/e2e/test_kml_iostudio.py`
- 统一调试台 UIA：`IODevice/scripts/e2e/test_kml_platform_bench.py`
- 平台仿真器：`IOUI/MP-KML/tools/kml_platform_sim.py`（无真机时手测）

自动化覆盖：

1. 打开后先发 A1，回中确认后切 A0；
2. `:A0,2.00,-1.50,30.0` 精确匹配；
3. 10.004 → `10.00`，-0.004 → `0.00`（无 `-0.00`）；
4. Z=1000 → `50.0`；
5. B0 粘包/拆包；
6. 断链 → `DI[5]`/`_event.alarm`，恢复后自动重连；
7. `DO[9]` 保持为 1 只触发一次回中。

## 8. 已知限制与后续

- 无 yaw、无软件急停、无设备 ACK、无硬件故障码。
- `actual_pitch/roll` 未实现，需要现场几何参数（P2）。
- `platform_at_target` 在未启用几何时只按 Z 轴判定。
- Android 构建待接入（代码已按 POSIX socket 分支编写，尚未加入 `Build-AndroidPayload.ps1`）。

## 9. 本轮验收记录

2026-12-02：

- `MSBuild IOUI.sln /t:MP-KML /p:Configuration=Debug /p:Platform=x64` 通过
- `Release|x64`、`Debug|x86`、`Release|x86` 通过
- `pytest IODevice/scripts/e2e/test_kml_link.py -v`：**10 passed**
  - A0/A1 格式与 10Hz 节拍
  - 2.34° 精度、±10° / ±50mm 限幅、无 `-0.00`
  - B0 粘包/拆包、DI/AD 反馈
  - 回中上升沿、命令/状态链路断线重连
  - `_capabilities` / `kml.state` / `kml.position.set` / `close_action=level`
  - `status_mode=client`
- IOStudio 整链路：`test_kml_iostudio.py` **1 passed**
  - 真实 `IOStudio.exe` → 项目模式 `hardware/IODevice.xml` → IODevice → MP-KML
  - 播放 `mp_kml_demo.motion`，假平台收到 A1/A0 与非零姿态
- 统一调试台：`test_kml_platform_bench.py` **1 passed**
  - 设备列表 → 能力清单面板 → 勾选安全确认 → 「俯仰 +2°」
  - 假平台收到 `:A0,2.00,0.00,0.0`
  - UI 内实测「实时下发」：滑杆写入 `:A0,2.00,0.00,0.0`
  - 等轴测三缸平台：实线实际 / 虚线目标，1 前缸 / 2 后左缸 / 3 后右缸标注
  - AD 反馈修复：三缸实际高度按 `GetAxisKey` 读取 `Axis_48..50`，回中后显示 50 mm
- 集中本地发布：IOStudio **1.0.32**
  - `publish/iostudio/1.0.32/windows/IOStudio-1.0.32-win-x64.zip`
    - SHA256 `c9b651d0ffaf926a4969dfbec65b00ae43218297d384a97cd49a392234714b5e`
    - 160,028,797 bytes
  - `publish/iostudio/1.0.32/windows/IOStudio-Setup-1.0.32.exe`
    - SHA256 `309b28f1b452c2c94daea0f145f2b6abd969643dd4d3ba881077d7b715db5ffc`
    - 135,784,814 bytes
  - 发布包内含 MP-KML DLL、配置、schema、`IODevice.KML.xml`、`mp_kml_demo.motion`
  - 设备表预设包含 `SystemReady` / `LinkFault` / `Homed` / `FeedbackAlive` 连通性指示
  - 统一调试台为能力清单驱动：KML/FXK/MP-YDL 提供 `motion.ui`，NJLJ/NJQK 回退
  - 随包设备表预设 6 份：KML / YDL / FXK / NJLJ / NJQK / Simulator
  - 项目模式启动时自动把随包预设补到 `<project>/hardware`，菜单可直接切换
  - 设备表菜单显示中文名与说明；NJQK=南京全控，FXK=飞荇客
  - 用发布包重新跑 IOStudio + 统一调试台 + 设备表预设检查：**4 passed**
- KML 自动化链路测试：**10 passed**（Debug 源码树）
- 三项 KML 测试合计：**12 passed**
- 能力清单解析探针：**MANIFEST PROBE OK**


