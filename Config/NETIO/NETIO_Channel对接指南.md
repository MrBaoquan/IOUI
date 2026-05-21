# NETIO Channel 对接指南

版本: v1.0.0  
日期: 2026-04-27  
目录位置: `IOUI/Config/NETIO/`  
适用范围: `NETIO` 插件接入方、`IODevice` C++ 调用方、`IODevice_CSharp_Wrapper` 调用方、Unity / GUI / 外部节点开发者

相关文档:

- `../IOUI通用设备接入约定.md`
- `IOUI/Config/NETIO/NETIO_架构及使用文档.md`
- `IOUI/Config/NETIO/NETIO_协议统一实施文档.md`
- `docs/动感平台统一通道协议约定.md`

---

## 1. 这份文档解决什么问题

这份文档只回答一件事: **接入方如何通过 IODevice Plugin Channel 与 NETIO 对接。**

如果你的问题是“不是 NETIO，而是任意 IOUI 设备应该怎样接入”，应先看 [`IOUI通用设备接入约定.md`](../IOUI通用设备接入约定.md)。NETIO 文档是在那个通用约定之上的网络插件特化说明。

重点不是 `config.ini` 怎么写，也不是 `io.*` 业务语义怎么扩展，而是:

- 哪些 channel 是标准 channel。
- 每个 channel 的方向、语义、载荷格式是什么。
- 宿主侧应该优先用哪个 API。
- 哪些能力属于 NETIO 特有，哪些能力已经上升为 IODevice 通用数据面能力。

---

## 2. 分层边界

### 2.1 IODevice 与 IOUI 的边界

- `IOUI / NETIO` 负责把 `udp / tcp / ws` 传输抹平，并实现网络侧 peer、server、outbound client、帧收发。
- `IODevice` 负责提供统一的 Plugin Channel 宿主接口，不要求上层直接理解某个 IOUI 插件的内部细节。
- `PluginChannel` 是 **IODevice 级标准能力**。
- `NETIO` 是其中一个具体插件实现，它在标准能力之上定义了自己的网络语义和一组保留 channel。

### 2.2 两类能力要区分

#### A. IODevice 通用数据面能力

这部分能力不应只被理解为 NETIO 私有约定，而应理解为所有插件都可以复用的通用模式:

- `_capabilities`: 插件能力声明查询
- `_rpc.req` / `_rpc.res`: 请求-响应模式
- `_event`: 结构化事件推送

#### B. NETIO 网络桥接能力

这部分是 NETIO 为了做网络节点互联提供的特定能力:

- `in`
- `out`
- `_sendto`
- `_peers`
- `_self`

### 2.3 哪些实现值得沉淀成公共代码

结合当前 `NETIO` 实现，建议只沉淀“和具体网络桥无关”的那一层，而不是把 `NETIO` 整体抽成所有插件的基类。

适合沉淀的部分:

- 保留 channel 常量: `_capabilities`、`_event`、`_rpc.req`、`_rpc.res`
- `SetPluginChannelDispatcher` 的保存与调用封装
- 字节缓冲区转文本 payload 的小工具
- 通用 `_event` / `_rpc.res` 信封的基础拼装模式

不适合沉淀的部分:

- `in / out / _sendto / _peers / _self`
- peer 注册表、`_hello` 握手、sid / addr 路由
- UDP / TCP / WS server、client、重连与广播逻辑
- `io.*` 与 legacy Event 的协议映射

当前仓库里的 `vendor/includes/IOUIChannelHelper.hpp` 就是这一思路的起点，`NETIO` 已开始直接复用其中的保留 channel 常量、dispatcher binding 和文本 payload helper。

---

## 3. 标准 channel 总表

| channel         | 方向        | 层级          | 用途                              | 载荷格式              |
| --------------- | ----------- | ------------- | --------------------------------- | --------------------- |
| `in`            | 插件 → 宿主 | NETIO         | 对端发来的原始业务帧上行          | UTF-8 JSON 文本       |
| `out`           | 宿主 → 插件 | NETIO         | 向当前对端集合广播业务帧          | UTF-8 JSON 文本       |
| `_sendto`       | 宿主 → 插件 | NETIO         | 定向发送给指定 `sid` 或 `ip:port` | `target\n<frameJson>` |
| `_peers`        | 双向        | NETIO         | 查询当前 peer 快照                | 返回 JSON 数组        |
| `_self`         | 宿主 → 插件 | NETIO         | 设置本节点 `name/tags/role`       | JSON 对象             |
| `_event`        | 插件 → 宿主 | IODevice 通用 | 结构化事件上行                    | JSON 对象             |
| `_capabilities` | 双向        | IODevice 通用 | 查询插件能力声明                  | 返回 JSON 对象        |
| `_rpc.req`      | 宿主 → 插件 | IODevice 通用 | 发起通用请求                      | JSON 对象             |
| `_rpc.res`      | 插件 → 宿主 | IODevice 通用 | 请求响应回包                      | JSON 对象             |

结论:

- 如果你要做“把某帧广播出去”，用 `out`。
- 如果你要“向某个节点定向发一帧”，用 `_sendto`。
- 如果你要“知道这个插件支持哪些 channel / topic / 模式”，先查 `_capabilities`。
- 如果你要“调用插件某个命令并等待回包”，走 `_rpc.req/_rpc.res`。
- 如果你要“监听 peer_join / peer_leave / peer_update 这类插件事件”，订阅 `_event`。

---

## 4. 各 channel 对接细则

### 4.1 `in`

`in` 是 NETIO 把外部网络对端发来的 JSON 帧原样上送给宿主的入口。

典型特点:

- 载荷通常是 `evt / req / ack` 三类业务帧。
- 若来源是某个 inbound session，插件可能注入 `_src` 字段，便于宿主后续定向回包。
- `_hello` 不会原样透传到上层业务，它优先用于更新 peer 注册表并触发 `_event`。

典型示例:

```json
{
  "type": "req",
  "name": "list_films",
  "id": 1,
  "data": {},
  "_src": "7ff6b2c0:0001"
}
```

### 4.2 `out`

`out` 的语义是“向当前网络对端集合广播一帧”，不是“发给默认 remote”。

具体行为:

- `ws/tcp`: 广播给所有 inbound session 和所有已连接 outbound client。
- `udp`: 扇出给 `remotes=` 列表中的所有目标。

适用场景:

- 广播业务事件
- 广播状态同步
- 广播 `req / evt / ack` 业务帧

不适用场景:

- 只想回复原请求方
- 只想发给某个指定 ip:port

这两种场景应使用 `_sendto`。

### 4.3 `_sendto`

`_sendto` 是 NETIO 特有的“定向发送”入口。

格式:

```text
sid:<sid>
{"type":"ack","name":"list_films","id":1,"data":{"code":0}}
```

或:

```text
192.168.1.20:9600
{"type":"evt","name":"play","data":{}}
```

约定:

- 第一行是目标。
- 后续全文是完整 JSON 帧。
- `target` 支持两种形式:
  - `sid:<sessionId>`
  - `ip:port`

推荐用法:

- 宿主收到 `in` 帧后，如果存在 `_src`，优先用 `_sendto` 回 `sid:<_src>`。
- 若你明确知道对端地址，也可以直接写 `ip:port`。

### 4.4 `_peers`

`_peers` 用于读取当前 NETIO 节点视角下的 peer 注册表快照。

返回值是 JSON 数组，单项典型结构为:

```json
{
  "sid": "out:192.168.1.10:9600",
  "protocol": "ws",
  "addr": "192.168.1.10:9600",
  "role": "outbound",
  "name": "UNIPlayer",
  "tags": ["player", "theater"],
  "sinceMs": 123456,
  "lastSeenMs": 123999
}
```

适用场景:

- GUI 展示在线节点
- 诊断连接状态
- 调试 `_hello` / peer 生命周期

### 4.5 `_self`

`_self` 用于设置本节点的身份信息，随后 NETIO 会把新的 `_hello` 广播给所有对端。

示例:

```json
{
  "name": "CinemaControl",
  "role": "peer",
  "tags": ["gui", "control"]
}
```

推荐在设备打开后尽早设置一次，避免 peer 列表里只有地址没有业务身份。

### 4.6 `_event`

`_event` 是通用事件上行通道，NETIO 当前主要用于推送 peer 生命周期事件。

当前典型事件:

- `peer_join`
- `peer_leave`
- `peer_update`

示例:

```json
{
  "evt": "peer_join",
  "data": {
    "sid": "out:192.168.1.10:9600",
    "protocol": "ws",
    "addr": "192.168.1.10:9600",
    "role": "outbound"
  }
}
```

说明:

- NETIO 当前 `_event` 的 JSON 形态是 `{evt, data}`。
- `IODevice::BindPluginEvent(...)` 会把它提升成统一的 `PluginMessage` 事件回调模型供 C++ 宿主使用。

### 4.7 `_capabilities`

`_capabilities` 是插件能力声明入口，建议任何新接入方第一次对接时都先查它。

NETIO 当前返回的核心字段包括:

- `plugin`
- `version`
- `rpc`
- `protocol`
- `channels`

示例:

```json
{
  "plugin": "NETIO",
  "version": 1,
  "rpc": true,
  "protocol": "ws",
  "channels": [
    {
      "name": "in",
      "direction": "plugin_to_host",
      "contentType": "application/json",
      "mode": "stream"
    },
    {
      "name": "out",
      "direction": "host_to_plugin",
      "contentType": "application/json",
      "mode": "stream"
    },
    {
      "name": "_rpc.req",
      "direction": "host_to_plugin",
      "contentType": "application/json",
      "mode": "request"
    }
  ]
}
```

建议上层用这个结果做:

- 接入自检
- 调试页展示
- 插件能力版本判断

### 4.8 `_rpc.req` / `_rpc.res`

这是 IODevice 通用请求-响应数据面，NETIO 当前已接入基础 topic。

NETIO 当前已实现 topic:

- `netio.capabilities`
- `plugin.capabilities`
- `netio.peers`

请求示例:

```json
{
  "requestId": "req-001",
  "topic": "netio.peers",
  "contentType": "application/json",
  "payload": {}
}
```

响应示例:

```json
{
  "requestId": "req-001",
  "ok": true,
  "contentType": "application/json",
  "payload": []
}
```

失败响应示例:

```json
{
  "requestId": "req-002",
  "ok": false,
  "contentType": "application/json",
  "payload": null,
  "errorMessage": "unsupported NETIO rpc topic"
}
```

---

## 5. 宿主侧推荐 API

### 5.1 C++ 宿主 (`IODevice`)

优先级建议:

#### A. 原始 channel API

- `WritePluginChannel`
- `BindPluginChannel`
- `UnbindPluginChannel`

适用场景:

- 你需要完全掌控原始字节流。
- 你要直接处理 `in / out / _sendto` 这类 NETIO 专有 channel。

#### B. 通用高阶 API

- `QueryPluginCapabilities(...)`
- `SendPluginRequest(...)`
- `BindPluginEvent(...)`

适用场景:

- 查询能力
- 执行 request-response
- 订阅 `_event`

结论:

- **NETIO 专有桥接行为**，继续用原始 channel API。
- **通用能力查询 / RPC / Event**，优先用高阶 API。

补充理解:

- `in / out` 属于“原始帧桥接通道”，本质上是 transport bridge。
- `_event` 属于“结构化插件事件”，本质上是 event plane。
- `_rpc.req / _rpc.res` 属于“请求-响应控制面”，本质上是 control plane。

因此，`BindPluginChannel` 和 `BindPluginEvent` 不是二选一关系，而是“底层通道订阅”和“标准事件订阅”的上下层关系。

### 5.2 C# 宿主 (`IODevice_CSharp_Wrapper`)

推荐顺序同上。

底层 raw API（native/C ABI 保留，公开 C# façade 已收口）:

- `WritePluginChannel(string channelName, byte[] data)`
- `BindPluginChannel(string channelName, Action<string, byte[]> handler)`
- `UnbindPluginChannel(string channelName, int handlerId)`

高阶 API:

- `QueryPluginCapabilities(...)`
- `SendPluginRequest(...)`
- `BindPluginEvent(...)`
- `SendPluginMessage(...)`
- `BindPluginMessage(...)`
- `UnbindPluginMessage(...)`

说明:

- C# `BindPluginEvent` 当前把回调参数暴露为 `Action<string, byte[]>`，便于保持和现有原始 channel 模型一致。
- 如果后续要做更强类型包装，可以在 C# façade 层再加 JSON 反序列化 helper，但不应把这种设备特有便利逻辑继续下沉回 NETIO 插件。

当前边界结论:

- 对普通业务代码，`C# façade` 已不再暴露 `WritePluginChannel / BindPluginChannel / UnbindPluginChannel`。
- NETIO 业务层已迁移到标准消息面: `netio.frame.in / netio.frame.out / netio.frame.sendto / netio.self.update`。
- `in / out / _sendto / _self` 保留为 legacy 兼容入口，不再作为 C# 扩展层的主路径。

标准消息面 API:

- `SendPluginMessage(...)`
- `BindPluginMessage(...)`
- `UnbindPluginMessage(...)`

这样可以把以下场景从 raw channel 中收口出来:

- `sensor.*` 流消息
- `control.*` 命令消息
- `vendor.*` 私有消息

而 raw channel 仅保留给:

- 调试抓包
- 原始协议桥接
- 少量必须处理裸字节的高级场景

---

## 6. 推荐对接顺序

建议新接入方按以下顺序对接:

1. 先确认 `config.ini` 中 `protocol / port / remotes` 正确。
2. 设备打开后立即查询 `_capabilities`。
3. 通过 `netio.self.update` 设置自身身份，让 peer 注册表有业务身份。
4. 订阅 `netio.frame.in` 和 `_event`。
5. 如需业务广播，写 `out`。
6. 如需定向回包，写 `_sendto`。
7. 如需插件能力查询或插件命令调用，走 `SendPluginRequest(...)`。

---

## 7. 常见误区

### 7.1 把 `out` 当成“发给一个默认远端”

这是错误理解。`out` 是广播/扇出语义，不是单点语义。

### 7.2 把 `_rpc.req` 当成 NETIO 私有接口

这也不准确。NETIO 只是当前实现了 `_rpc.req/_rpc.res`，它们本质上属于 IODevice 通用数据面能力。

### 7.3 收到 `req` 后直接再写 `out` 回 `ack`

多客户端场景下，这会把回包广播给所有人。应优先从入站帧里拿 `_src`，再走 `_sendto` 回发给原 session。

### 7.4 把 peer 生命周期当业务消息写到 `in`

peer 生命周期应通过 `_event` 获取，不应和业务帧消费混在一起。

---

## 8. 当前实现状态与下一步留白

截至 2026-04-27，当前 NETIO 已完成:

- `in / out / _sendto / _peers / _self / _event`
- `_capabilities`
- `_rpc.req / _rpc.res` 基础 topic
- `IODevice` C++ / C Wrapper / C# Wrapper 对齐

当前尚未做深的部分包括:

- 更丰富的 RPC topic 体系
- 把 `_event` 进一步标准化为统一 `{name, payload}` 风格
- 在 `IODevice` 中补一层标准 `message` API，承接自定义消息与流消息
- 让更多 IOUI 插件复用 `_capabilities / _rpc / _event` 三件套

所以现阶段最稳妥的对接原则是:

- 把 `in / out / _sendto / _peers / _self` 视为 NETIO 网络桥接能力。
- 把 `_capabilities / _rpc.req / _rpc.res / _event` 视为 IODevice 通用插件数据面能力。
- 后续若 `IODevice` 补齐 `message` API，则应把普通 `C#` 业务扩展从 raw channel 迁移到 `request / event / message` 三层标准面。
