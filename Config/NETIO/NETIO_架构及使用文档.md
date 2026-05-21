# NETIO 架构及使用文档

> 版本: v1.2.0
> 日期: 2026-04-22
> 目录位置: `IOUI/Config/NETIO/`
> 适用范围: NETIO 插件 (C++)、IODevice / IOToolkit C# Wrapper、Unity UNIPlayer、CinemaControl GUI
> 相关实施文档:
>
> - `IOUI/Config/NETIO/NETIO_协议统一实施文档.md`
> - `IOUI/Config/NETIO/NETIO_Channel对接指南.md`
>
> **v1.2.0 变更**
>
> - 新增 §2.4 `io.*` IO 控制命名空间说明
> - §4.2 config 字段表补齐 v2 IO 控制面网关字段
> - §7 `SetRemoteAddress` / `SetRemoteAxis` 语义更新 — 三协议统一, 不再做 `*1000` 放大
> - 小节编号校正

本文档面向“配置使用者”和“IOToolkit 接入开发者”，目标是回答四个问题:

1. NETIO 在整个系统里到底处于哪一层。
2. `config.ini` 每个字段的真实语义是什么。
3. 在 IOToolkit / C# / Unity / GUI 层应该怎么用。
4. 常见拓扑、配置模板、排障方法分别是什么。

---

## 一、NETIO 是什么

NETIO 是 IOUI 插件体系中的“网络设备插件”，把 WebSocket / TCP / UDP 三种网络传输统一抽象成 IODevice 插件通道和帧协议。

它解决的问题不是“做一个 socket server”，而是:

- 让 GUI、Unity、.NET 工具、外部控制器都通过同一套帧协议互联。
- 让上层业务代码只关心 `evt / req / ack`，不直接处理 WS/TCP/UDP 差异。
- 让 IODevice / IOToolkit 生态里的设备实例，天然具备网络收发能力。

### 1.1 分层位置

```text
┌──────────────────────────────────────────────────────────────┐
│ 上层业务                                                    │
│ CinemaControl / UNIPlayer / IOStudio / .NET App / 外部程序  │
└──────────────────────────┬───────────────────────────────────┘
                           │ IOToolkit.NetIO API
                           ▼
┌──────────────────────────────────────────────────────────────┐
│ IOToolkit C# Wrapper                                         │
│ NetIOExtensions.cs / NetFrame.cs / IODevice.SendPluginMessage │
└──────────────────────────┬───────────────────────────────────┘
                           │ Plugin Message / Event
                           ▼
┌──────────────────────────────────────────────────────────────┐
│ NETIO 插件 (IOUI-Win64-NETIO.dll / IOUI-Win32-NETIO.dll)     │
│ - ws server / tcp server / udp
│ - outbound client 管理
│ - peers 注册表
│ - req/ack/evt 路由
└──────────────────────────┬───────────────────────────────────┘
                           │ Socket / Datagram
                           ▼
┌──────────────────────────────────────────────────────────────┐
│ 对端节点                                                     │
│ GUI / UNIPlayer / 其它 IOToolkit 节点 / 外部程序             │
└──────────────────────────────────────────────────────────────┘
```

---

## 二、帧协议

NETIO 统一使用 JSON 帧，信封结构如下:

```json
{
  "type": "evt | req | ack",
  "name": "command_or_event_name",
  "id": 1,
  "data": {}
}
```

### 2.1 三种帧

| 类型  | 用途                  | 是否带 `id` |
| ----- | --------------------- | ----------- |
| `evt` | 单向事件通知          | 否          |
| `req` | 请求-响应模式的请求帧 | 是          |
| `ack` | 对 `req` 的回包       | 是          |

### 2.2 ack 业务载荷约定

推荐 `ack.data` 使用统一包装:

```json
{ "code": 0, "data": {} }
```

失败时:

```json
{ "code": 1001, "msg": "xxx failed" }
```

### 2.3 `_src` 注入

当插件收到入站 `req/evt/ack` 时，会在插件内部解析阶段为帧补充来源 session 信息，并在 C# `NetFrame` 侧暴露 `SrcSid`。

这使得多客户端场景下，上层可以用 `AckTo(..., srcSid)` 把回包只发回原发起方，而不是广播给所有客户端。

`_hello` 是特例: 握手后双方会自动交换 `{type:"evt", name:"_hello"}`，插件会用它更新 peers 注册表中的 `name / tags / role` 信息。

### 2.4 `io.*` IO 控制命名空间 (当前主协议)

IOToolkit C# 扩展 API 和节点之间的远程 DI/AD 控制统一使用 `io.*` 命名空间的 `evt` 帧:

| `name`        | 含义           | `data.channels` 值语义                        |
| ------------- | -------------- | --------------------------------------------- |
| `io.set_di`   | 稀疏写入 DI    | 通道索引 → 0/1                                |
| `io.set_ad`   | 稀疏写入 AD    | 通道索引 → short 原值 (**不再 `*1000` 放大**) |
| `io.set_all`  | DI/AD 混合写入 | 通道索引 → 数值                               |
| `io.zero_di`  | DI 通道全置零  | `channels` 可省略                             |
| `io.zero_ad`  | AD 通道全置零  | `channels` 可省略                             |
| `io.zero_all` | 所有通道全置零 | `channels` 可省略                             |

标准 payload 形式:

```json
{
  "type": "evt",
  "name": "io.set_di",
  "data": { "channels": { "12": 1, "13": 0 } }
}
```

与老协议 `{id, evt:"SetDI", msg, data}` 的对应关系、入站双协议兼容规则、节点控制面网关策略, 见 [`NETIO_协议统一实施文档.md`](./NETIO_协议统一实施文档.md).

---

## 三、Plugin Channel 语义

NETIO 对 IOToolkit 暴露的是“插件通道”，不是直接暴露 socket。

如果你当前的目标是“按 channel 对接”，优先阅读 [`NETIO_Channel对接指南.md`](./NETIO_Channel对接指南.md)。本节保留为总览说明。

### 3.1 通道清单

| 通道      | 方向        | 用途                            | 典型载荷                                |
| --------- | ----------- | ------------------------------- | --------------------------------------- |
| `in`      | 插件 → 宿主 | 对端发来的原始帧                | 整帧 JSON UTF-8                         |
| `out`     | 宿主 → 插件 | 向当前所有连接广播原始帧        | 整帧 JSON UTF-8                         |
| `_sendto` | 宿主 → 插件 | 定向发给指定 `sid` 或 `ip:port` | `sid:<sid>\n<frameJson>`                |
| `_peers`  | 双向        | 获取 peers 快照                 | 任意触发值 / JSON 数组                  |
| `_self`   | 宿主 → 插件 | 设置本节点身份信息              | `{name?, tags?, role?}`                 |
| `_event`  | 插件 → 宿主 | 插件内部事件 (`peer_join` 等)   | `{type:"evt",name:"peer_*",data:{...}}` |

### 3.2 `out` 的真实含义

底层 raw channel `out` 的真实语义是:

- `ws/tcp`: 广播给所有 inbound session + 所有已连接 outbound client
- `udp`: 扇出给 `remotes=` 列表里的所有目标

它不是“发给默认 remote”的接口。

### 3.3 UDP 兼容别名

`protocol=udp` 时，插件仍兼容历史别名:

- `netio.udp.in`
- `netio.udp.out`

新项目建议统一使用标准通道名 `in / out`。

### 3.4 `_sendto` 格式

`_sendto` 的 payload 首行是目标，后面是整帧 JSON:

```text
sid:abcdef123456
{"type":"ack","name":"ping","id":1,"data":{"code":0}}
```

或:

```text
192.168.1.20:9600
{"type":"evt","name":"play","data":{}}
```

---

## 四、config.ini 配置语义

目录中的 [config.ini](o:\DevModules\IODevice\IOUI\Config\NETIO\config.ini) 是 NETIO 的标准配置模板。

### 4.1 当前标准模板

```ini
[default]
protocol=ws
port=9600
ws_path=/ws
self_name=UNIPlayer
peer_timeout_ms=15000
heartbeat_interval=0
# remotes=192.168.1.10:9600,192.168.1.11:9600

[device_0]
protocol=ws
port=9600
ws_path=/ws
```

### 4.2 字段说明

| 字段                 | 适用协议 | 含义                                       |
| -------------------- | -------- | ------------------------------------------ |
| `protocol`           | 全部     | 单 device 使用的协议: `udp` / `tcp` / `ws` |
| `port`               | 全部     | 本地绑定/监听端口                          |
| `ws_path`            | ws       | WebSocket 路径                             |
| `self_name`          | ws/tcp   | `_hello` 中的本机名称                      |
| `peer_timeout_ms`    | ws/tcp   | peer 超时清理阈值                          |
| `heartbeat_interval` | udp      | UDP 心跳周期，0 关闭                       |
| `remotes`            | 全部     | 出站对端列表，唯一出站配置来源             |

#### v2 新增 — IO 控制面网关 (协议统一升级)

| 字段                      | 适用协议 | 默认     | 含义                                                                                                                                               |
| ------------------------- | -------- | -------- | -------------------------------------------------------------------------------------------------------------------------------------------------- |
| `io_outbound_dialect`     | 全部     | `legacy` | **仅控制 C++ `SetDeviceDO` 板卡通道出站**. `legacy`=旧协议; `frame`=io.\* 新协议; `auto`=两者各发一份. **C# 扩展 API 不读此字段**, 已固定为 frame. |
| `allow_io_control`        | 全部     | `0`      | 是否接受入站 `io.*` 控制帧                                                                                                                         |
| `allow_legacy_io_event`   | 全部     | `1`      | 是否接受入站旧 `{evt:"SetDI/SetAD/..."}`                                                                                                           |
| `io_control_source_scope` | 全部     | `any`    | IO 控制来源范围: `any` / `inbound` / `outbound`                                                                                                    |
| `io_control_allow_ips`    | 全部     | (空)     | 来源 IP 白名单 (逗号分隔; 空表示该维度不限)                                                                                                        |
| `io_control_allow_names`  | 全部     | (空)     | 来源 peer name 白名单                                                                                                                              |
| `io_control_allow_tags`   | 全部     | (空)     | 来源 peer tag 白名单                                                                                                                               |

白名单三个维度之间为 **AND** 关系 (单个维度空 = 不限). 详细策略见 [`NETIO_协议统一实施文档.md`](./NETIO_协议统一实施文档.md) §10.

### 4.3 `remotes=` 的真实语义

`remotes=` 是三协议统一的出站配置来源。

示例:

```ini
remotes=192.168.1.10:9600,192.168.1.11:9600
```

含义:

- `ws/tcp`: 为每条地址创建一条 outbound client，并参与广播
- `udp`: `out` 通道无目标发送时，对列表逐条 `sendRaw`

### 4.4 为什么不再保留 `remote_ip / remote_port`

旧版本里 `remote_ip / remote_port` 曾经被当成“默认单点目标”，后来引出 BUG-059:

- ws 模式下把 `out` 短路到一条死 outbound 连接
- GUI 只能收到 `_hello`，收不到后续 `progress / status_changed`

现版本统一删除这一歧义配置，只保留 `remotes=`，避免一份配置在不同协议下被解释成不同含义。

---

## 五、三种协议示例

### 5.1 示例 A: WS 服务端，供 GUI 连入

适合:

- CinemaControl GUI ↔ UNIPlayer
- 浏览器 / Electron / Web 前端控制

```ini
[device_0]
protocol=ws
port=9600
ws_path=/ws
self_name=UNIPlayer
peer_timeout_ms=15000
```

对端连接地址:

```text
ws://127.0.0.1:9600/ws
```

### 5.2 示例 B: TCP 双向节点互联

适合:

- 两个 IOToolkit 节点互联
- 主从机互控
- 非浏览器环境的轻量级 socket 接入

```ini
[device_0]
protocol=tcp
port=9700
self_name=NodeA
peer_timeout_ms=15000
remotes=192.168.1.20:9700
```

说明:

- 本机监听 `9700`
- 同时主动拨号到 `192.168.1.20:9700`
- `out` 会广播给入站和已连接出站

### 5.3 示例 C: UDP 扇出

适合:

- 老设备兼容
- 多目标广播式下发
- 不要求连接态和 req/ack 严格对账的轻量场景

```ini
[device_0]
protocol=udp
port=20000
heartbeat_interval=5
remotes=192.168.1.10:20001,192.168.1.11:20001
```

说明:

- `out` 无目标发送会扇出到两台目标主机
- 若 `remotes` 为空，则 `out` 直接丢弃本帧

---

## 六、典型拓扑与使用场景

### 6.1 单 UNIPlayer + 单 GUI

最常见播控场景:

- UNIPlayer: `protocol=ws`, `port=9600`, `ws_path=/ws`
- GUI: 连接 `ws://host:9600/ws`
- GUI 发 `list_films / load_film / play / pause / resume / stop / back_to_idle`
- UNIPlayer 回 `status_changed / progress / film_ended`

### 6.2 单 UNIPlayer + 多 GUI

多个 GUI 可以同时连同一台 UNIPlayer。

关键要求:

- 所有 `req` 回包都必须使用 `AckTo(..., srcSid)`
- 否则会出现“某个 GUI 收到不属于自己的 ack”

### 6.3 两个 IOToolkit 节点互联

节点 A:

```ini
[device_0]
protocol=tcp
port=9700
remotes=192.168.1.20:9700
```

节点 B:

```ini
[device_0]
protocol=tcp
port=9700
```

结果:

- A 主动拨到 B
- 双方交换 `_hello`
- A/B 均可通过 `Emit / EmitAckAsync / OnRequest / AckTo` 互相调用

### 6.4 多 UNIPlayer 互联

每台 UNIPlayer 同时具备:

- server 能力: 接收入站 GUI/节点连接
- outbound 能力: 通过 `remotes=` 主动拨到其它 UNIPlayer

该模式适合后续主从机协同、跨节点转发、统一播控。

---

## 七、IOToolkit 层如何使用

### 7.1 IODevice 侧基础能力

IOToolkit C# Wrapper 里，NETIO 最终挂在某个 `IODevice` 实例上。

常用基础接口:

```csharp
var dev = IODeviceController.GetIODevice("cinema");
```

通过 `IODevice` 可以做两类事:

1. 使用 `IOToolkit.NetIO` 扩展 API (业务层首选)
2. 使用 `IOToolkit.NetIOChannelExtensions` 远程 IO 控制 API (`SetRemoteKeyDown/Up/Axis/...`)
3. 直接写插件通道 (协议调试专用)

### 7.2 远程 IO 控制扩展 (v2 frame-only)

`NetIOChannelExtensions` 所有方法内部改为直接发送 `io.*` frame, 不再走 OAxis_240-248.

| 方法                                            | 行为                                                                                                                       |
| ----------------------------------------------- | -------------------------------------------------------------------------------------------------------------------------- |
| `SetRemoteAddress(ip, port)`                    | 存为该设备默认目标. 后续控制帧自动走 `_sendto` 定向到该地址; 未设置时走 `out` 广播/扇出. **三协议 (udp/ws/tcp) 语义统一**. |
| `SetRemoteKeyDown(key)` / `SetRemoteKeyUp(key)` | 发 `io.set_di`, `channels={key:1}` / `{key:0}`                                                                             |
| `SetRemoteAxis(key, value)`                     | 发 `io.set_ad`, `channels={key:value}`. **原值下发, 不做 `*1000` 放大** (对端 `GetDeviceAD` 读取的 short 值 = 发送值).     |
| `EmitNetEvent(key)`                             | 连发两帧 `io.set_di`: 1 → 0                                                                                                |
| `ZeroRemoteDI()` / `ZeroRemoteAD()`             | 发 `io.zero_di` / `io.zero_ad`                                                                                             |
| `PropagateDIEvents(ext, start, count)`          | 未变, 内部转调 `SetRemoteKeyDown/Up` 自动享受新协议                                                                        |

```csharp
var dev = IODeviceController.GetIODevice("cinema");
dev.SetRemoteAddress("192.168.1.20", 9600); // 可选; 不设则广播
dev.SetRemoteKeyDown(NetIOKeyCode.Play);    // → {type:evt, name:io.set_di, data:{channels:{16:1}}}
dev.SetRemoteAxis("Axis_00", 512);          // → {type:evt, name:io.set_ad, data:{channels:{0:512}}}
dev.ZeroRemoteDI();                          // → {type:evt, name:io.zero_di, data:{channels:{}}}
```

> 迁移提醒: `SetEventMode / GetEventMode` 仍保留签名, 仅用于兼容显式 `SetEventMode + SetDO(OAxis_xx) + DOImmediate` 老写法.
> 新代码不应再依赖.

---

## 八、C# / .NET 业务消息使用方式

### 8.1 推荐: 使用 NetIOExtensions

命名空间:

```csharp
using IOToolkit;
using IOToolkit.NetIO;
```

#### 广播事件

```csharp
var dev = IODeviceController.GetIODevice("cinema");
dev.Emit("status_changed", "{\"state\":\"idle\"}");
```

#### 请求并等待 ack

```csharp
var filmsJson = await dev.EmitAckAsync("list_films", "{}", 5000);
```

#### 订阅事件

```csharp
dev.On("progress", dataJson =>
{
    Console.WriteLine(dataJson);
});
```

#### 注册请求处理器

```csharp
dev.OnRequest("ping", (id, dataJson, srcSid) =>
{
    dev.AckTo("ping", id, "{\"code\":0,\"data\":{}}", srcSid);
});
```

### 8.2 低层: 直接用 Plugin Channel

#### 直接广播一帧

```csharp
var frame = "{\"type\":\"evt\",\"name\":\"play\",\"data\":{}}";
dev.SendPluginMessage("netio.frame.out", frame);
```

#### 直接定向发送

```csharp
var payload = "{\"target\":\"sid:abcdef123\",\"frame\":{\"type\":\"ack\",\"name\":\"ping\",\"id\":1,\"data\":{\"code\":0}}}";
dev.SendPluginMessage("netio.frame.sendto", payload);
```

#### 拉 peers

```csharp
var peersJson = await dev.GetPeersJsonAsync();
```

建议:

- 业务代码优先用 `Emit / EmitAckAsync / On / OnRequest / AckTo`
- 只有做 native 调试或插件底层排障时才直接操作 raw Plugin Channel

---

## 九、Unity / UNIPlayer 使用方式

在 UNIPlayer 里，一般不直接在每个业务点写 `SendPluginMessage`，而是通过 `影院.xml` + `SceneEntryScript` + `FunctionLibrary` 来接。

### 9.1 典型模式

#### GUI -> Unity 命令

```xml
<IOEvent trigger="cinema:play@channel"
         onTrigger="log('[cinema] <= play'); ResumeVideo()"/>
```

#### Unity -> GUI 事件

```xml
<Event onVideoStarted
       ="cinema.Emit('status_changed', jobj('state', 'playing', 'film_id', '%1', 'duration_ms', calc(videoPage.Duration * 1000)))"/>
```

### 9.2 当前播控已使用的命令

- `list_films`
- `load_film`
- `play`
- `pause`
- `resume`
- `stop`
- `seek`
- `emergency_stop`
- `back_to_idle`
- `set_do`

### 9.3 当前播控已使用的事件

- `status_changed`
- `progress`
- `film_ended`
- `alarm`
- `device_status`

---

## 十、GUI / TS 使用方式

CinemaControl 通过 `NetIOClient.ts` 封装 WebSocket 连接，通过 `CinemaService.ts` 暴露业务 API。

### 10.1 连接

```ts
await netio.connect("ws://localhost:9600/ws");
```

### 10.2 广播事件

```ts
netio.emit("play", {});
```

### 10.3 req / ack

```ts
const films = await netio.emitAck("list_films", {});
```

### 10.4 订阅事件

```ts
netio.on("progress", (payload) => {
  console.log(payload);
});
```

播控 GUI 业务层推荐只经由 `CinemaService` 调用，不要在页面里直接拼帧。

---

## 十一、典型接入场景

### 11.1 场景 A: 单 GUI 控单 UNIPlayer

配置:

- UNIPlayer: `protocol=ws`, `port=9600`, `ws_path=/ws`
- GUI: `ws://host:9600/ws`

适合:

- 影院播控主场景
- 单机或主控机控制单台播放器

### 11.2 场景 B: 多 GUI 控单 UNIPlayer

配置不变，多个 GUI 都连同一台 UNIPlayer。

关键要求:

- Unity req 回包必须使用 `AckTo(srcSid)`
- 否则多个 GUI 会收到彼此的 ack

### 11.3 场景 C: 多 UNIPlayer 互联

配置:

```ini
protocol=ws
port=9600
remotes=192.168.1.20:9600,192.168.1.21:9600
```

效果:

- 本机既监听，也主动拨到其它节点
- `_hello` 自动交换身份
- 通过 `_peers` 获取对端清单

### 11.4 场景 D: UDP 扇出到多目标

配置:

```ini
protocol=udp
port=20000
remotes=192.168.1.10:20001,192.168.1.11:20001
```

效果:

- `out` 广播会向两个目标逐个发 UDP

---

## 十二、部署与文件落位

当前 NETIO 相关部署文件通常包括:

- `IOUI-Win64-NETIO.dll`
- `IOUI-Win32-NETIO.dll`
- `Config/NETIO/config.ini`

UNIPlayer 插件目录示例:

- `UNIPlayer/Assets/Plugins/IOToolkit/Plugins/x86_64/ExternalLibraries/IOUI-Win64-NETIO.dll`
- `UNIPlayer/Assets/Plugins/IOToolkit/Plugins/x86/ExternalLibraries/IOUI-Win32-NETIO.dll`
- `UNIPlayer/Assets/Plugins/IOToolkit/Plugins/x86_64/ExternalLibraries/Config/NETIO/config.ini`
- `UNIPlayer/Assets/Plugins/IOToolkit/Plugins/x86/ExternalLibraries/Config/NETIO/config.ini`

建议:

- 源模板始终以当前目录下的 `config.ini` 为准
- 每次重编 NETIO DLL 后，同步把本目录配置复制到最终插件部署目录

---

## 十三、常见问题与排障

### 13.1 GUI 只能收到 `_hello`，收不到 `progress / status_changed`

典型原因:

- 旧版 DLL + 旧配置语义冲突
- 仍然使用了已废弃的 `remote_ip / remote_port`
- 实际部署目录里的 `config.ini` 不是当前模板

处理:

- 确认 DLL 已升级到移除 `defaultRemote` 的版本
- 确认 `config.ini` 只保留 `remotes=`，没有 `remote_ip / remote_port`
- 确认部署目录配置已同步

### 13.2 多 GUI 下 ack 串台

原因:

- Unity / .NET 侧使用了 `Ack()` 而不是 `AckTo(..., srcSid)`

处理:

- 在 `OnRequest` 回调里使用 `srcSid` 回包

### 13.3 outbound client 一直连不上

原因:

- `remotes=` 地址写错
- 对端未监听相应 `port`
- ws 路径不匹配 (`/ws`)

处理:

- 检查地址、端口、`ws_path`
- 确认对端 server 已启动

### 13.4 UDP 模式 `out` 没反应

原因:

- `remotes=` 为空

处理:

- 补充至少一个 `remotes=ip:port`

### 13.5 多 GUI / 多节点下 `_src` 为空

原因:

- 帧来自 outbound client 自己的本地回环
- 或当前场景本来就是 udp，没有 session sid

处理:

- 多客户端 req/ack 场景必须保证路径上有真实 session
- 若 `srcSid` 为空，只能退化为广播回包

### 13.6 `_peers` 拉不到对端名称

原因:

- 对端没有设置 `_self`
- 或 `_hello` 尚未完成交换

处理:

- 在业务启动时尽早设置 `_self`
- 建连后等待一次 `_hello` 再读 `_peers`

---

## 十四、代码索引

| 层级       | 文件                                                                       | 关键符号                                                      |
| ---------- | -------------------------------------------------------------------------- | ------------------------------------------------------------- |
| C++ 插件   | `IOUI/NETIO/Source/Private/IOUI.cpp`                                       | `HandleInboundText` / `WritePluginChannel` / `kChannelSendTo` |
| C++ 传输   | `IOUI/NETIO/Source/Private/NetIoServers.hpp`                               | `BeastWsServer` / `AsioTcpServer` / `BeastWsClient`           |
| C# Wrapper | `IODevice/IODevice_CSharp_Wrapper/IOToolkit/Extensions/NetFrame.cs`        | `NetFrame` / `SrcSid` / `TryParse`                            |
| C# Wrapper | `IODevice/IODevice_CSharp_Wrapper/IOToolkit/Extensions/NetIOExtensions.cs` | `Emit` / `EmitAckAsync` / `OnRequest` / `AckTo`               |
| Unity      | `UNIPlayer/Assets/StreamingAssets/Configs/Demo/影院.xml`                   | `cinema:*@channel` / `status_changed` / `progress_timer`      |
| Unity      | `UNIPlayer/Assets/Develop/Scripts/SceneEntryScript.cs`                     | `Back2Idle` / `PlayVideo`                                     |
| TS GUI     | `CinemaControl/src/net/NetIOClient.ts`                                     | `emit` / `emitAck` / `on` / `onRequest`                       |
| TS GUI     | `CinemaControl/src/services/CinemaService.ts`                              | `listFilms` / `loadFilm` / `backToIdle`                       |

---

## 十五、推荐实践

### 15.1 配置层

- 三协议统一只写 `remotes=`
- 不再引入 `remote_ip / remote_port` 这类别名
- 一个 `device_N` 只用一个 `protocol`

### 15.2 业务层

- 业务代码优先使用 `NetIOExtensions`
- GUI 页面优先经由业务 service，不直接操作协议帧
- 多客户端 req/ack 场景强制使用 `AckTo`

### 15.3 文档与模板

- 本目录 `config.ini` 作为标准模板
- 本目录 `NETIO_架构及使用文档.md` 作为配置与接入说明
- 不再维护第二份 NetIO 主文档，统一以本目录文档为准

---

## 十六、版本与里程碑

- v1.0.0 (2026-04-22): 初版整理完成，覆盖 NETIO 架构、`config.ini` 语义、IOToolkit / Unity / GUI 使用说明。
- v1.1.0 (2026-04-22): 合并旧 `docs/NetIO_架构文档.md` 的高价值内容，补齐 `_hello / _src` 说明、典型拓扑、代码索引、排障条目，并将本目录文档升级为唯一维护版本。

---

## 十七、结论

NETIO 在 IOToolkit 体系中的定位，不是单纯的“网络库”，而是“把网络传输能力做成 IODevice 插件”的一层统一抽象。

对于使用者，核心只需要记住三件事:

1. 出站配置只写 `remotes=`。
2. 广播走 `out`，定向走 `_sendto`。
3. 业务层优先用 `IOToolkit.NetIO` 的 `Emit / EmitAckAsync / On / OnRequest / AckTo`，不要自己手写一套协议适配。

这样 GUI、Unity、.NET 工具、外部控制器就都能挂在同一条 NETIO 总线上工作。
