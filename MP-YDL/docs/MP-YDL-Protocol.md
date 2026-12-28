# MP-YDL 通道与协议约定

版本: v1.0.0 | 日期: 2026-06-03 | 协议: motion-channel-v1

## 平台概况

影动力播控平台 (`gaming_motion_platform`)，面向体感游戏的动感座椅+特效控制。通过 UDP JSON 与播控端双向通讯。

- **角色**: 本插件以**游戏端**身份参与；**播控端**是厂家的服务软件。
- **端口约定** (原厂协议 §1.1):
  - 播控端端口 = 30120 —— 插件**发往**这里 (`config.xml` 的 `port`)
  - 游戏端端口 = 30121 —— 插件**监听**自己这一侧 (`config.xml` 的 `localPort`)
- 设备打开后自动发送 Ready 状态、自动维持 1s 心跳
- 无安全约束装置、无门控、无载具转运

## 报文格式 (NetMsgJson)

原厂协议规定报文为 `{ "Cmd": <字符串枚举>, "Para": <对象> }`:

- `Cmd`: 字符串命令枚举 (如 `GamePlatform_Cylinder`)。
- `Para`: **嵌套 JSON 对象** (原厂确认), **不是**转义后的 JSON 字符串:

  ```json
  {"Cmd":"GamePlatform_GameState","Para":{"GameState":"Ready"}}   // 正确
  {"Cmd":"GamePlatform_GameState","Para":"{\"GameState\":\"Ready\"}"}  // 错误
  ```

- 无 `Para` 的命令 (如心跳 `GamePlatform_Heart`) 省略该字段。
- 接收侧对两种形态均容忍: 优先按嵌套对象解析, 回退兼容旧的转义字符串 (灰度过渡)。

## 输出通道 (DO)

**环境特效域 (DO[16..31])**

| 通道 | 名称 | YDL 协议 | 说明 |
|---|---|---|---|
| DO[6] | heave | `Cylinder HeightRatioList` | 电缸升降，值域 0..1000 → YDL 0.0..1.0 |
| DO[16] | water | `PlatformEffect Water` | 喷水，非 0 即开 |
| DO[18] | wind | `CustomMixEffect FanStrength` | 风扇风速：0=关，1=满速，2..100=2..100% |
| DO[20] | hot | `PlatformEffect Hot` | 热风，非 0 即开 |
| DO[22] | vibrate | `PlatformEffect RoadFeelShake` | 震动，非 0 即开 |
| DO[24] | scent | `CustomMixEffect SmellOpen` | 香味，非 0 即开 |

**硬件交互扩展域 (DO[48..63])**

| 通道 | 名称 | YDL 协议 | 说明 |
|---|---|---|---|
| DO[48] | shoot (hw_aux_1) | `PlatformEffect Shoot` | 射击/被击中动作反馈，非 0 即开 |
| DO[49] | action (hw_aux_2) | `PlatformEffect Action` | 通用动作反馈 (Attacked/CustomActionEffect/Pose)，非 0 即开 |

### 风扇风速

原厂协议中 `CustomMixEffect.EffectData.FanStrength` 是 `float (0–1)`。当前 MP-YDL 的 DO[18] 映射为：

- `0` → `FanStrength=0`（关闭）
- `1` → `FanStrength=1`（兼容旧的“开=满速”语义）
- `2..100` → `FanStrength=0.02..1.0`
- `>100` → 截断为 `1.0`

因此 IOStudio 若要编排风速，风机轨道必须是浮点轨：

```json
{
  "role": "wind",
  "channel": "OAxis_18",
  "value_type": "float",
  "engineering_range": 100,
  "neutral": 0
}
```

门控 `level` 使用归一化值：`0.35` → DO[18]=35 → `FanStrength=0.35`。
推荐使用固定档位（`fade_ms=0`），避免连续 ramp 在每帧值变化时高频发送 UDP。

注意：`DI[18]` 只反馈风机开/关，不反馈真实风速；DO[18] 可回读最后下发档位。风机不支持反向。
说明:
- 所有通道均为边沿触发: 值变化时才发送指令，重复写入相同值不会重复发送。
- 环境特效放在环境特效域，游戏动作放在硬件扩展域，符合统一协议分区约定。
- DO[0..5]、DO[8..15]、DO[25..47]、DO[50..63] 为标准保留位，本插件暂不使用。

**播控联动域 (DO[64..65])** — 厂商私有扩展区，见统一通道协议 §3.4

影动力要求播控端收到**游戏端就绪**后才进入控制态（原厂协议 §5.2，标注"必需"）。
按 IOHUB 既有约定，**一个通道就是一条命令**，由作者在 `.motion` 里决定何时宣告 ——
插件不自作时序判断。

| 通道 | 名称 | YDL 协议 | 说明 |
|---|---|---|---|
| DO[64] | game_ready | `GameState Ready` | 宣告就绪；播控端据此进入控制态 |
| DO[65] | game_over | `GameState GameOver` | 游戏结束；播控端据此结算 |

- **值变化到非 0 时发一条**，发送完该通道**回读即复位**（IOHUB `output_hold=false` 语义）。
  所以作者写一次就是一条报文，不必先拉低再拉高。
- 复位的是**回读值**，不是比较状态 —— 宿主每帧强制全量下发 DO（`FlushDO` @60fps），
  比较状态若一并归零会让保持住的通道 60Hz 重发。
- `OpenDevice` 成功后仍会自动发一次 `Ready`（覆盖"内容还没开播"的窗口）。

## 输入通道 (DI)

每个 DI 通道均为独立开关量 (0/1):

**安全与运行态域 DI[0..15] + DI[46]（真实链路健康，非 DO 回显）**

原厂协议未提供"平台状态查询"能力，但本端可以**真实观测**以下信号，因此如实上报：

| 通道 | 名称 | 判据 | 说明 |
|---|---|---|---|
| DI[0] | system_ready | 设备已开 且 本端 UDP 已成功绑定 | 可接受运动/特效命令 |
| DI[5] | fault_active | 绑定失败 或 最近一次发送失败 | 当前存在故障 |
| DI[7] | busy | 最近 200ms 内有过下发 | 有动作正在执行 |
| DI[46] | interlock_ok | 3s 内收到过播控端消息 | 链路在线；断链 → 联锁不成立 |

**环境特效状态域 DI[16..31]（指令回读，非实测）**

| 通道 | 名称 | 来源 | 说明 |
|---|---|---|---|
| DI[16] | water_on | DO 指令回读 | 最近一次下发的喷水命令 |
| DI[18] | wind_on | DO 指令回读 | 最近一次下发的风扇命令 |
| DI[20] | hot_on | DO 指令回读 | 最近一次下发的热风命令 |
| DI[22] | vibrate_on | DO 指令回读 | 最近一次下发的震动命令 |
| DI[24] | scent_on | DO 指令回读 | 最近一次下发的香味命令 |

**硬件扩展状态域 DI[48..63]**

| 通道 | 名称 | 来源 | 说明 |
|---|---|---|---|
| DI[48] | shoot_on | DO 指令回读 | 最近一次下发的射击反馈命令 |
| DI[49] | action_on | DO 指令回读 | 最近一次下发的动作反馈命令 |
| DI[56] | key_Up | KeyState bit3 | 方向上 |
| DI[57] | key_Down | KeyState bit4 | 方向下 |
| DI[58] | key_Left | KeyState bit5 | 方向左 |
| DI[59] | key_Right | KeyState bit6 | 方向右 |
| DI[60] | key_Front | KeyState bit7 | 前进 |
| DI[61] | key_Back | KeyState bit8 | 后退 |
| DI[62] | key_Fire | KeyState bit9 | 射击 |
| DI[63] | key_Skill | KeyState bit10 | 技能 |

**播控联动回读域 DI[64..73]（真实入站数据）**

| 通道 | 名称 | 来源 | 说明 |
|---|---|---|---|
| DI[64..72] | platform_state | 入站 `GameState` one-hot | 依次为 NULL/Opening/Idle/Prepare/Ready/Playing/Pause/GameOver/GameClose，**播控端回发**的状态 |
| DI[73] | param_received | 入站 `GamePara` | 已收到播控端回发的游戏参数 |

说明:
- **DI[0..15] / DI[46] 是真实链路健康**（见上表），不是 DO 命令镜像；
- `DI[16..31]` / `DI[48..49]` 是**指令回读**（取自 `prevDO`），仅表示"最近下发过什么"，
  不代表硬件实测状态 —— 原厂协议无状态查询。调用方需按此语义解读（能力声明
  `feedback.commanded_echo` 中已显式标注）。
- `DI[56..63]` 直接来自 `KeyState` 入站报文的按键位，是真实入站数据。
- **DI[64..73] 是真实入站数据**，但来源与 DO[64..65] 严格分开：前者读的是**播控端回发**的
  状态（`GetPlatformGameState`，只由入站写），后者是我们**自己发出**的状态。若混用
  `currentGameState`（收发两头都写），编排层会把自己发的读成"平台已回复"，形成自环。
- 按键放在 DI[56..63]、播控联动回读放在 DI[64..73]，均属厂商私有扩展区，不占用标准状态位。

## 模拟量通道 (AD)

**平台姿态实际值域 AD[0..15]**

| 通道 | 名称 | 单位 | 说明 |
|---|---|---|---|
| AD[5] | actual_z | 0..1000 | 电缸高度**指令回读**（最近下发的指令值，非实测；原厂协议无位移反馈） |

## PluginChannel 扩展

| 通道 | 方向 | 用途 |
|---|---|---|
| `_capabilities` | 双向 | 能力声明查询 |
| `_event` | 插件→宿主 | YDL 消息事件转发 (push 模型) |
| `_rpc.req` / `_rpc.res` | 双向 | RPC 请求/响应 |
| `ydl.gamestate` | 宿主→插件 | 发送游戏状态 |
| `ydl.cylinder` | 宿主→插件 | 发送电缸控制 (JSON: `{HeightRatioList:[...]}`) |
| `ydl.effect` | 宿主→插件 | 发送特效 (JSON: `{effectType:"Wind", isOpen:true}`) |
| `ydl.coin` | 双向 | 投币续玩信息 (JSON: `{NeedCoins:N, CurrentCoins:N}`) |

## 自动行为

| 行为 | 触发时机 | 说明 |
|---|---|---|
| 就绪通知 | `OpenDevice` 成功后 | 自动发送 `GameState=Ready` 向游戏端声明已就绪 |
| 心跳 | 设备打开期间 | 自动 1s 间隔发送 `Heart`，无需 DO 控制 |
| 事件推送 | 收到游戏端消息 | 后台接收线程解析后立即通过 `_event` 通道推送给宿主 (push 模型) |

## 游戏状态机

```
NULL → Opening → Idle → Prepare → Ready → Playing ↔ Pause
                                                ↓
                                            GameOver → Idle / GameClose
```

## 币数与续玩

- 游戏端发送 `ContinueGameRequest` 时，插件通过 `_event` 通知宿主
- 宿主通过 `ydl.coin` 通道或直接调用 `SendContinueGameCoinInfo` 回复币数
- 游戏端发送 `ContinueGameStart` 后恢复游戏

## IODevice 集成

### 加载链路

```
IOStudio (C#)
  → IORoot.SetConfig("Config/IODevice.xml").Load()
    → IOApplication::DyLoad() [C++]
      → UInputSettings::Initialize() ← 解析 XML
        → RawIOFactory::CreateRawInput()
          → ExternalIO(IOUIDLL) ← LoadLibraryA("IOUI-Win64-MP-YDL.dll")
            → Initialize() → OpenDevice()
            → 每帧: GetDeviceDI / GetDeviceAD / SetDeviceDO / RefreshStreamingData
```

### IODevice.xml 配置

```xml
<Device Name="YDL-0" Type="External" DllName="MP-YDL" Index="0">
  <OAction Name="Water"  Label="喷水"><Key Name="OAxis_16"/></OAction>
  <OAction Name="Wind"   Label="风扇"><Key Name="OAxis_18"/></OAction>
  <OAction Name="Hot"    Label="热风"><Key Name="OAxis_20"/></OAction>
  <OAction Name="Vibrate" Label="震动"><Key Name="OAxis_22"/></OAction>
  <OAction Name="Scent"  Label="香味"><Key Name="OAxis_24"/></OAction>
  <OAction Name="Shoot"  Label="射击"><Key Name="OAxis_48"/></OAction>
  <OAction Name="Action" Label="动作"><Key Name="OAxis_49"/></OAction>
  <OAction Name="Heave"  Label="电缸"><Key Name="OAxis_6"/></OAction>
</Device>
```

- `DllName="MP-YDL"` → 加载 `IOUI-Win64-MP-YDL.dll`
- `Index="0"` → 传给插件的 `deviceIndex` 参数
- `OAction` → IOStudio 中展示的输出动作语义名

### IOUI 插件接口契约 (extern "C")

| 函数 | 必需 | 说明 |
|------|------|------|
| `Initialize()` → DeviceInfo* | 是 | 返回 InputCount/OutputCount/AxisCount |
| `OpenDevice(uint8 idx)` → int | 是 | 打开设备，返回 1 成功 |
| `CloseDevice(uint8 idx)` → int | 是 | 关闭设备 |
| `SetDeviceDO(uint8 idx, short*)` → int | 是 | 每帧调用，设置数字输出 |
| `GetDeviceDO(uint8 idx, short*)` → int | 是 | 每帧调用，读取输出回显 |
| `GetDeviceDI(uint8 idx, BYTE*)` → int | 是 | 每帧调用，读取数字输入 |
| `GetDeviceAD(uint8 idx, short*)` → int | 是 | 每帧调用，读取模拟量 |
| `RefreshStreamingData(...)` → int | 是 | 每帧调用，不用返回 0 |
| `WritePluginChannel(...)` → int | 否 | 宿主→插件 通道写入 |
| `SetPluginChannelDispatcher(...)` → int | 否 | 注册插件→宿主 事件回调 |

### 部署步骤

1. MSBuild: `IOUI.sln /t:MP-YDL /p:Configuration=Debug /p:Platform=x64`
2. 复制 DLL: `IOUI/Binaries/Win64/Debug/IOUI-Win64-MP-YDL.dll` → `IODevice/Binaries/Win64/Debug/ExternalLibraries/`
3. 复制 Config: `IOUI/Config/MP-YDL/` → `IODevice/Binaries/Win64/Debug/ExternalLibraries/Config/MP-YDL/`
4. 复制 IODevice.xml: `IODevice/Config/IODevice.xml` → `IODevice/Binaries/Win64/Debug/Config/`

## 文件清单

| 文件 | 说明 |
|---|---|
| `config.xml` | UDP 连接配置 (ip/port/localPort) |
| `docs/MP-YDL-Protocol.md` | 本文档 |
| `影动力协议文档.md` | 影动力原始协议 (Markdown) |
| `影动力播控平台标准协议V1.0.09.pdf` | 影动力原始协议 (PDF) |

## 修复记录 (2026-10-08, 协议接入审查后)

审查方法与验收测试见 `IODevice/docs/MP-YDL接入审查.md`；
链路验收用例 `IODevice/scripts/e2e/test_ydl_link.py`（抓真实 UDP 报文断言）。

| 问题 | 修复 |
|---|---|
| `Para` 未做 JSON 转义，实测 **97% 报文非法**，游戏端必然解析失败 | `BuildNetMsgJson` 对 `Cmd`/`Para` 做 JSON 字符串转义（新增 `JsonEscape`/`JsonUnescape`）。实测修复后 **0 条非法** |
| 接收侧按“未转义”解析 `Para`，与协议相反（只修发送会造成收发不对称） | `HandleReceivedMessage` 先**反转义**再解析；字段提取容忍空白、可选引号，并新增 `GameState` 状态更新 |
| 配置缺失/结构不符时空指针崩溃 | `InitDevice` 逐级判空，失败返回 0 |
| 配置错误时 `MessageBoxA` + `exit(-1)` **杀掉整个宿主** | 改为写日志并返回 0，由宿主决定是否禁用设备 |
| `bind` 错误码被忽略，端口占用静默失败 | 检查 `ec` 并明确告警（`localPort ... BIND FAILED`） |
| 电缸按“值变化即发”，实测 **22ms/条（≈45Hz）**，协议建议 50ms | 新增 `CylinderLoop` 节流线程：只保留最新目标值，按 ≥50ms 间隔且值有变化才发。实测 **54.8ms** |
| `Intensity` 直接下发宿主归一化值（实测 `Intensity:1`），协议规定 0-100 | 开关型用法**不再发送** `Intensity`；仅在携带 >1 工程量时按 1..100 下发 |
| 香味走 `CustomMixEffect` 时把 `FanStrength/WaterOpen` 写死为 0/false，会误关已开的风扇/水 | 新增 `SendSmellEffect`，自动带上当前风扇/水状态 |
| `AxisCount = 0` 但实现了 `GetDeviceAD` → 宿主 `if (axisCount > 0)` 跳过，`AD[5]` 成死代码（且与本文档矛盾） | `Initialize()` 改为 `AxisCount = 16`（统一协议的“平台姿态实际值域 AD[0..15]”），`AD[5]` 现在可被宿主读取 |
| 发送失败静默 | `SendToRemote` 检查 `ec` 并记录失败原因 |

### 第二轮 (端口角色与可观测性)

| 问题 | 修复 |
|---|---|
| **P1-4 端口角色反了**: 插件是"游戏端", 却 `localPort=30120`(播控端端口) / `port=30121`(游戏端端口) —— 占着播控端的端口, 又把游戏端方向的命令发给游戏端端口 | `config.xml` 改为 `port=30120`(发往播控端) / `localPort=30121`(监听游戏端)。实测插件日志: `local=30121(bound), remote=127.0.0.1:30120` |
| **`SO_REUSEADDR` 导致端口无法独占**: Windows 下带 `SO_REUSEADDR` 的 socket 会被其它进程**抢占**同一端口, 多实例还会静默共享 | 去掉 `reuse_address(true)`。实测 netstat: `0.0.0.0:30121` 由插件进程独占 |
| **插件日志不可见**: 只用 `OutputDebugStringA`, 未附加调试器时完全看不到, 现场无法排查 | 新增 `YDLDevice::AppendLog`, 同时落盘到 `<LogDir>/MP-YDL.log` (自动建目录, 2MB 封顶) |

> 仍待与原厂确认：`localPort=30120`（协议中播控端端口）却发送“游戏端→播控端”方向的
> `PlatformEffect`/`Cylinder`，端口角色与命令方向不一致（见审查文档 P1-4）。

> 反馈分两类：`DI[16..31]`/`DI[48..49]`/`AD[5]` 仍是**指令回读**（取自 `prevDO`），
> 原厂协议未提供平台状态查询能力；已在文档与能力声明（`feedback.commanded_echo`）中标注为
> "指令回显，非真实测量"。
>
> **P1-3 已解决**：`DI[0] system_ready` / `DI[5] fault_active` / `DI[7] busy` / `DI[46] interlock_ok`
> 改由**真实链路健康**驱动（绑定/发送失败 → fault；3s 内收到播控端消息 → interlock_ok），
> 不再是命令镜像。已用 `scripts/e2e/test_ydl_closed_loop.py` 双向闭环验证。

### 第三轮 (Para 形态修正, 2026-10-09)

经与原厂确认，`Para` 应为**嵌套 JSON 对象**，而非第一轮修复时采用的“转义 JSON 字符串”：

| 问题 | 修复 |
|---|---|
| 发送侧把 `Para` 序列化为转义字符串（`"Para":"{\"GameState\":\"Ready\"}"`），与原厂不符 | `BuildNetMsgJson` 改为原样内嵌 `Para`（`"Para":{...}`）；`Cmd` 仍做 JSON 转义 |
| 接收侧把 `Para` 当字符串读取，无法解析原厂发来的嵌套对象 | 新增 `TryGetJsonRawValue`：按平衡括号原样取出嵌套对象再解析；**兼容**旧的转义字符串形态 |

> 说明：第一轮把“未转义的**非法**报文”修成“转义字符串”，两种外层都是合法 JSON，
> 区别只在 `Para` 的值是“字符串”还是“对象”。以本轮为准。
> 验收用例 `test_ydl_link.py` / `test_ydl_closed_loop.py` 已改为断言“`Para` 是对象”。


## GameState 双向日志 (2026-10-29)

按原厂协议 V1.0.09 §2/§5.2，`GamePlatform_GameState` 为双向命令。插件现在对
`Ready`、`GameOver` 以及其它 GameState 统一记录 wire 级入站/出站：

```text
MP-YDL [GameState][OUT] state=Ready remote=127.0.0.1:30120 result=1 wire={"Cmd":"GamePlatform_GameState","Para":{"GameState":"Ready"}}
MP-YDL [GameState][IN] state=Ready wire={"Cmd":"GamePlatform_GameState","Para":{"GameState":"Ready"}}
```

- `OUT.result=1` 表示 `send_to` 成功；`0` 表示发送失败。
- `IN` 保留原厂原始 JSON，便于核对 `Para` 是嵌套对象还是旧式字符串。
- 编排层仍负责会话序号、ACK 窗口匹配和 `Player.log` 审计记录；插件不解释业务会话。
