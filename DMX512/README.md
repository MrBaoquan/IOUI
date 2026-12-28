# DMX512 IOUI 插件

面向河北省馆展项的 DMX512 输出插件。主链路是 **PluginChannel**（`dmx.frame` 整帧写入），
DO/DOF 仅作为 IOStudio 调试与单色矩阵兼容面保留。

- 插件 DLL：`IOUI-Win64-DMX512.dll`
- 工程：`IOUI/DMX512/DMX512.vcxproj`
- 宿主测试：`IOStudio --dmx-smoke`
- 配置：`Config/DMX512/config.ini`（随设备表/项目走）

## 1. 构建与部署

```powershell
# 在 IOUI 仓库根目录
$msbuild = (Get-Command MSBuild.exe -ErrorAction Stop).Source
& $msbuild IOUI.sln /t:DMX512 /p:Configuration=Release /p:Platform=x64
```

产物：

```text
IOUI/Binaries/Win64/Release/IOUI-Win64-DMX512.dll
```

部署（IOStudio 非项目模式）：

```text
<IOStudio>/ExternalLibraries/IOUI-Win64-DMX512.dll
<IOStudio>/ExternalLibraries/Config/DMX512/config.ini
```

部署（`--project` / Unity 项目模式）：

```text
<project>/hardware/Config/DMX512/config.ini
```

设备表：

```xml
<Device Name="dmx0" Type="External" DllName="DMX512" Index="0" />
```

插件配置查找顺序：

1. 宿主下发的插件配置根：`<root>/Config/DMX512/config.ini`
2. DLL 同目录：`ExternalLibraries/Config/DMX512/config.ini`

找不到配置时使用内置默认值（simulator、96 路、30Hz）。

## 2. 配置项

`config.ini` 的 `[dmx]` 是主配置；`device_0`、`device_1` 可覆盖同一进程内的多个实例。

```ini
[dmx]
; simulator | raw_serial | enttec_usb_pro | artnet | m220
protocol=simulator
port=COM3
baud=250000
data_bits=8
stop_bits=2
parity=none
universe=0
start_slot=1
output_count=96
refresh_hz=30
break_us=120
mab_us=12
value_scale=normalized   ; normalized: 0..1 | dmx255: 0..255
gamma=2.2
max_brightness=0.8
blackout_on_close=1
channel_order=rgb
wiring=row_major         ; row_major | column_major | serpentine
rows=12
cols=8

[artnet]
; Loopback only. Configure the receiving node explicitly for live Art-Net.
target_ip=127.0.0.1
port=6454

[enttec]
baud=57600

[m220]
baud=9600
```

| 键 | 说明 |
| --- | --- |
| `protocol` | 传输实现：`simulator` / `raw_serial` / `enttec_usb_pro` / `artnet` / `m220` |
| `port` | 串口名，如 `COM3` |
| `baud` / `data_bits` / `stop_bits` / `parity` | 通用串口参数；DMX 直连通常 250000 8N2 |
| `start_slot` | 第一路输出对应的 DMX 槽位（1..512） |
| `output_count` | 逻辑输出路数，1..255（受 IOUI `DeviceInfo.OutputCount` 的 BYTE 上限约束） |
| `refresh_hz` | 发送频率，1..44；DMX512 现场通常 30–40Hz |
| `break_us` / `mab_us` | BREAK / MAB 时长（微秒），仅原生串口传输使用 |
| `value_scale` | DO/DOF 输入值域：`normalized`（0..1）或 `dmx255`（0..255） |
| `gamma` / `max_brightness` | DO/DOF 映射到 0..255 时的亮度整形 |
| `blackout_on_close` | 关闭设备时补发全 0 帧 |
| `channel_order` | `rgb` / `rgbw` 等，供 C# 矩阵封装使用 |
| `wiring` | 矩阵布线：行优先、列优先、蛇形 |
| `rows` / `cols` | 矩阵尺寸，对应 `dmx.test` 的 `cell` 与 C# `DmxMatrixLayout` |
| `[m220] baud` | M-220 的 RS485 波特率，默认 9600 8N1 |

> `output_count` 最大 255 是 IOUI ABI 的限制。需要完整 512 槽时走 `dmx.frame`，
> 它不经过 `DeviceInfo.OutputCount`。

## 3. 传输实现

| 传输 | 状态 | 说明 |
| --- | --- | --- |
| `simulator` | 已验证 | 只统计帧数/哈希，无硬件依赖；IOStudio 冒烟默认使用 |
| `raw_serial` | 已实现，待硬件验证 | 通用 USB-RS485：250000 8N2 + `SetCommBreak`。Windows 串口驱动的 BREAK 实际长度受驱动影响，`break_us` 只能作为下限提示 |
| `enttec_usb_pro` | 已实现，待硬件验证 | Enttec DMX USB Pro：“Output Only Send DMX Packet”，57600 8N1，`0x7E 0x06 0x01 0x02 ... 0xE7`。适配器自身维持 DMX 刷新，插件仅在帧变化或 1Hz 保活时发送，避免 57600 串口被 30Hz 整帧塞满 |
| `artnet` | 已验证（本机 UDP） | Art-Net 4 ArtDMX，UDP 6454，`universe` 按 Net/SubUni 拆分 |
| `m220` | 已验证（实灯） | M-220 RS485→DMX512 模块 r2d 模式：`C8 00 Len C7 00 00 AddrHi AddrLo d0..dn`，默认 9600 8N1，按帧差量发送（每帧最多 15 通道） |
| `sACN` | 未实现 | 后续按需补充 |

Art-Net 包格式（530 字节）：

```text
"Art-Net\0" | OpCode 0x5000 (LE) | ProtVer 14 | Sequence | Physical 0
| SubUni | Net | Length 512 (BE) | 512 slots
```

M-220 r2d 命令（RS485，0-based 地址，Len 1..15）：

```text
C8 00 Len C7 00 00 AddrHi AddrLo d0 .. dn
```

示例：DMX 通道 1–3 = R/G/B 128：

```text
C8 00 03 C7 00 00 00 00 80 80 80
```

模块保持输出值，因此 `m220` 传输只在帧变化时发送差量；首帧会强制把 512 通道
清零一次，避免复用上一次会话的残留亮度。

## 4. PluginChannel 协议

### `dmx.frame`（host → plugin，二进制）

- 513 字节：`[0]` start code，`[1..512]` 槽位 1..512
- 512 字节：槽位 1..512，start code 隐式补 0
- 发送线程按 `refresh_hz` 持续重发当前帧

### `dmx.test`（host → plugin，JSON 文本）

```json
{"pattern":"checker"}
{"pattern":"all_on"}
{"pattern":"gradient"}
{"pattern":"walk"}
{"cell":true,"row":0,"col":0,"value":255}
{"blackout":true}
```

- `row/col` 从 0 开始，按 `rows/cols` 与 `wiring` 映射
- `value` 是 0..255 原始值，不再经过 gamma

### `dmx.blackout`

任意负载（可为空），立即把当前帧清零。

### `dmx.status`（host → plugin 请求；plugin → host 事件）

向 `dmx.status` 写入任意内容会触发一次事件；事件走保留通道 `_event`：

```json
{
  "name": "dmx.status",
  "timestampMs": 1795599438977,
  "payload": {
    "online": true,
    "transport": "simulator",
    "port": "COM3",
    "target": "COM3",
    "universe": 0,
    "fps": 31,
    "frames": 49,
    "outputCount": 96,
    "lastError": ""
  }
}
```

### `_capabilities`

返回插件支持能力与当前配置（JSON）。

### `_rpc.req`

支持 topic：`plugin.capabilities`、`dmx.capabilities`、`dmx.status`。

## 5. IOStudio 宿主冒烟

`IOStudio` 新增 CLI 动词，直接走“设备表 → 原生 IODevice → IOUI 插件 → PluginChannel”：

```powershell
IOStudio.exe `
  --project <project> `
  --dmx-smoke dmx0 `
  --dmx-pattern checker `
  --dmx-expect-transport simulator `
  --report <report.json> `
  --headless
```

退出码：`0` 通过，`2` 失败。

项目模式目录：

```text
<project>/hardware/IODevice.xml
<project>/hardware/Config/DMX512/config.ini
```

冒烟内容：

1. 等待 `MainWindowViewModel` 完成设备加载
2. 订阅 `dmx.status`（`DmxOutput.BindStatus`）
3. 发送 `dmx.test {"pattern":"checker"}`
4. 主动请求状态，等待跨过 1 秒 fps 统计窗口
5. 发送一帧 `dmx.frame`（槽位 1=10、2=20）
6. 再次请求状态并校验 `online / transport / frames`
7. 关闭设备（触发 blackout）

> 注意：自动化/沙箱环境里，IOStudio 子进程可能对项目根所在盘没有写权限。此时
> `SetIOLogDir` 或 `hardware/.runtime.lock` 会报访问被拒（与 DMX 插件无关）。
> 宿主测试请使用对 IOStudio 可写的目录；现场普通桌面会话下按项目实际路径部署即可。
> 本次自动化验证使用 `IODevice/.tmp/dmx-*-project`。

## 6. C# 封装（IOToolkit）

`IODevice_CSharp_Wrapper` 新增：

- `IODevice.SendPluginChannel(string, byte[])` / `(string, string)`
- `DmxFrameBuffer`：1..512 槽位访问，`Frame[1]` = DMX 槽位 1
- `DmxMatrix` / `DmxMatrixLayout`：行优先 / 列优先 / 蛇形
- `DmxOutput`：`Send`、`SendFrame`、`SendSlots`、`SendTest`、`RequestStatus`、`Blackout`、`BindStatus`
- `DmxStatus`：解析 `dmx.status`（`Transport`、`Port`、`Target`、`Fps`、`Frames` 等）

示例：

```csharp
var device = IODeviceController.GetIODevice("dmx0");
var output = new DmxOutput(device);

using (output.BindStatus(s => Console.WriteLine($"{s.Online} {s.Fps}fps {s.Frames}")))
{
    output.SendTest("{\"pattern\":\"checker\"}");
    output.RequestStatus();

    var frame = new DmxFrameBuffer();
    frame[1] = 255;
    output.Send(frame);

    var matrix = new DmxMatrix(output, new DmxMatrixLayout(12, 8, 1, 1, "RGB"));
    matrix.SetBrightness(0, 0, 255);
    matrix.Commit();
}
```

## 7. 验证记录

- 原生 ABI smoke：`Test/build_and_run.bat`，simulator 帧计数/hash、`dmx.frame`、`dmx.test`、`dmx.blackout`、DOF 回读
- IOStudio simulator：`--dmx-smoke` 通过，`fps=31`、`frames≈49`、`transport=simulator`
- Art-Net 本机 UDP：530 字节包，头 `Art-Net\0`、OpCode `0x0050`、Length 512，捕获到槽位 1=10、2=20
- 待硬件验证：真实 USB-RS485 / Enttec / 灯具通道顺序、gamma、矩阵布线

### 本机验证路径

在 x64 Visual Studio 开发者命令提示符中运行 `Test\build_and_run.bat`。脚本从自身位置解析头文件、Win64 Release 插件和配置根，测试可执行文件放在仓库的 `.tmp/dmx-smoke` 下。默认传输为模拟器。Art-Net 目标默认指向回环，实际联调前请在本机配置接收端。
