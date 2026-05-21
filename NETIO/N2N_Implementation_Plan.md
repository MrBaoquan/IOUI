# NETIO N:N 对等互联实施计划

> 目标: 让 `udp` / `tcp` / `ws` 三种协议下, 每个 NETIO 节点都能**精确指定远端节点**进行 DI/AD 通道控制与 NetFrame 事件投递, 同时可以**列出已连对端**, 支持按 sid/name/tag 寻址.
>
> 本文档与代码**同步演进**. 每完成一步, 更新对应任务的"状态"列与备注.

---

## 一、总体架构原则

1. **协议无关的业务语义**: 三种 protocol 在应用层表现完全一致 (`SetRemoteAddress → SetRemoteKeyDown` / `EmitTo` / `GetPeers` ...).
2. **对等节点**: 每个 NETIO 节点既是 server 也是 client; 出站连接按 `ip:port` 懒连接, 加入出站池; 入站连接登记到入站池.
3. **peer 注册表**: `DeviceContext::peers[sid] = PeerInfo`, 增减由 server/client 内部钩子维护.
4. **线格式**: 沿用 NetFrame `{type,name,id?,data?}`; DI/AD 通道事件以 `_`-前缀保留 name 或沿用旧 `{id,evt,msg,data}` 嗅探兼容.
5. **广播作为显式降级**: 默认所有发送定向; `BroadcastEmit` 作为可选 API, `udp` 下为 no-op (或按 peers 扇出).

---

## 二、实施阶段

### 阶段 1 — Peer 注册表最小可用 (MVP)

只覆盖 ws/tcp 的 server 端, udp 仍沿用 `SetRemoteAddress`. 立竿见影.

| ID  | 任务                                                                             | 状态 | 涉及文件             | 备注                                                 |
| --- | -------------------------------------------------------------------------------- | ---- | -------------------- | ---------------------------------------------------- |
| 1.1 | `PeerInfo` 结构体 (sid, protocol, addr, role, name?, sinceMs, lastSeenMs, tags?) | ✅   | `IOUI.cpp`           | 定义在 `DeviceContext` 内                            |
| 1.2 | `DeviceContext::peers` + 互斥量 + 辅助方法 `PeerAdd/PeerRemove/PeerTouch`        | ✅   | `IOUI.cpp`           |                                                      |
| 1.3 | `BeastWsServer` / `AsioTcpServer` 增加 `SetOnOpen/SetOnClose(sid, addr)` 回调    | ✅   | `NetIoServers.hpp`   | accept 时捕获 `remote_endpoint`                      |
| 1.4 | `OpenDevice` ws/tcp 分支注册 onOpen/onClose → 增删 `peers`                       | ✅   | `IOUI.cpp`           | OnMessage 也触发 `PeerTouch`                         |
| 1.5 | 保留通道 `_peers`: `WritePluginChannel("_peers")` → dispatcher 回推 JSON 快照    | ✅   | `IOUI.cpp`           | 避免引入新 C ABI 的七层改造                          |
| 1.6 | C# `NetPeer` 结构 + `GetPeers/GetPeersAsync/GetPeersJsonAsync` 扩展方法          | ✅   | `NetIOExtensions.cs` | `NetIOPeerExtensions` 静态类                         |
| 1.7 | C# `BroadcastEmit(name, data)` 扩展方法                                          | ✅   | `NetIOExtensions.cs` | 内部调 `Emit` 走 `out` 广播                          |
| 1.8 | 编译 + 部署到 UNIPlayer / UPM                                                    | ✅   | `release.cmd` 等     | UPM wrapper 可能被 Unity 进程锁定, 需关 Unity 后重试 |

**验收**: CinemaControl 前端 WS 连入后, C# 侧 `device.GetPeers()` 能返回该连接的 sid/addr; 掉线后 1s 内消失.

---

### 阶段 2 — 出站 Client + 定向发送 (N:N 核心)

| ID  | 任务                                                                                                         | 状态 | 涉及文件               | 备注                                      |
| --- | ------------------------------------------------------------------------------------------------------------ | ---- | ---------------------- | ----------------------------------------- |
| 2.1 | `BeastWsClient` 类: 懒连接 `ws://ip:port`, 缓存, 自动重连 (退避), 线程安全 `Send(text)`                      | ✅   | `NetIoServers.hpp`     | 指数退避 500ms→30000ms                    |
| 2.2 | `AsioTcpClient` 类: 懒连接 `ip:port`, NDJSON 行分帧, 同上                                                    | ✅   | `NetIoServers.hpp`     |                                           |
| 2.3 | `DeviceContext::outboundWs` / `outboundTcp` map (key=`ip:port`)                                              | ✅   | `IOUI.cpp`             |                                           |
| 2.4 | 配置支持 `remote_ip` / `remote_port` 在 ws/tcp 下生效; 支持 `remotes=a:1,b:2` 列表                           | ✅   | `IOUI.cpp::OpenDevice` | `ParseRemotes` + `SpawnOutboundWs/Tcp`    |
| 2.5 | `SetDeviceDO` ws/tcp 分支: 若 `InDOStatus[241..245]` 指定了 `ip:port` → 出站/入站匹配/懒拨号; 否则 broadcast | ✅   | `IOUI.cpp`             | 三级回退 outbound → inbound 匹配 → 懒拨号 |
| 2.6 | `_sendto` 保留通道 支持 `ip:port` 或 `sid:<sid>` 定向                                                        | ✅   | `IOUI.cpp`             | 避免新 C ABI                              |
| 2.7 | 出站 client 的入站消息同样喂给 `HandleInboundText` + 注册到 `peers` (role=outbound)                          | ✅   | `IOUI.cpp`             |                                           |
| 2.8 | C# `SetRemoteAddress` 文档更新, 三协议下语义一致                                                             | ✅   | `NetIOExtensions.cs`   | 现有 API 不变                             |

**验收**: 两台 NETIO 节点分别以 `protocol=tcp` 启动, 节点 A 调 `SetRemoteAddress(B_ip, 9700)` + `SetRemoteKeyDown(Key.Button_05)`, 节点 B 的 DI[5] 被置 1.

---

### 阶段 3 — 命名对端 + 握手 + 事件推送

| ID  | 任务                                                                                              | 状态 | 涉及文件                          | 备注                                                       |
| --- | ------------------------------------------------------------------------------------------------- | ---- | --------------------------------- | ---------------------------------------------------------- |
| 3.1 | 保留帧 `_hello`: `{type:"evt",name:"_hello",data:{name,role,version,tags}}`                       | ✅   | `IOUI.cpp::HandleInboundText`     | `BuildHelloFrame` 工厂                                     |
| 3.2 | 连上/被连上时自动发送 `_hello`                                                                    | ✅   | `IOUI.cpp`                        | inbound 在 OnOpen, outbound 在 OnConnect                   |
| 3.3 | `SetSelfName(name)` / `SetSelfTags(tags)` C# + `_self` 通道                                       | ✅   | `NetIOExtensions.cs` + `IOUI.cpp` | 通过 `_self` 保留通道, 无需新 C ABI; 作用后广播新 `_hello` |
| 3.4 | `_peer_join` / `_peer_leave` / `_peer_update` 事件向宿主推送 (走 `_event` 通道)                   | ✅   | `IOUI.cpp`                        | `PeerAddAndNotify`/`PeerRemoveAndNotify`/`PushEvent`       |
| 3.5 | C# `OnPeerJoin/OnPeerLeave/OnPeerUpdate` + `EmitTo(addr)` / `EmitToSid(sid)` / `EmitToName(name)` | ✅   | `NetIOExtensions.cs`              | `NetIONamingExtensions`                                    |
| 3.6 | udp peer 超时清理 (默认 `peerTimeoutMs=15000`, 每 1s 扫描)                                        | ✅   | `IOUI.cpp::GetDeviceDI` 内        | 复用轮询时机                                               |

**验收**: 节点 A 订阅 `_peer_join`, 启动节点 B 后 A 收到包含 `name="stage-right"` 的事件; `device.EmitToName("stage-right", ...)` 命中 B.

---

## 三、全局风险与对策

- **破坏现有 UDP 路径**: 阶段 1/2 不动 udp 的 `SetRemoteAddress`/`sendRaw` 路径. udp 的 peer 登记在阶段 3 才加超时清理.
- **线上格式兼容**: 保持旧 `{id,evt,msg,data}` 识别; 新增 `_`-前缀保留 name 作为叠加.
- **连接风暴**: 出站 client 连不上时退避上限 30s; 关闭 device 时必须 `Stop()` 所有 client.
- **线程安全**: 所有 `peers` 读写必须持锁; JSON 序列化在锁外进行.

---

## 四、变更日志

| 日期       | 事项                                                                                                                                                                                                                                             |
| ---------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------ |
| 2026-04-21 | 创建本文档; 阶段 1 开始                                                                                                                                                                                                                          |
| 2026-04-21 | 阶段 1.1–1.7 完成. NETIO.dll 构建通过 (722,432 B). IODevice_CSharp_Wrapper.dll 构建通过. Peer 查询改为走 `_peers` 保留通道 (无需新 C ABI)                                                                                                        |
| 2026-04-21 | 阶段 2 全部完成: `BeastWsClient`/`AsioTcpClient` + 出站池 + `remotes` 配置 + `SetDeviceDO` 三级寻址回退 + `_sendto` 通道                                                                                                                         |
| 2026-04-21 | 阶段 3 全部完成: `_hello` 握手 + `_self` 通道 + `_event` 推送 peer_join/leave/update + C# `SetSelfName/EmitTo/EmitToSid/EmitToName/OnPeerJoin/OnPeerLeave/OnPeerUpdate` + udp peer 超时扫描                                                      |
| 2026-04-21 | NETIO.dll = 956,928 B 部署到 UNIPlayer + UPM; Wrapper.dll = 92,672 B 部署到 UNIPlayer (UPM 可能被 Unity 锁, 待手动)                                                                                                                              |
| 2026-04-21 | 三协议默认对端语义对齐: ws/tcp 配置 `remote_ip`/`remote_port` 时填充 `defaultRemote`, `SetDeviceDO`/`WritePluginChannel("out")` 无显式目标时优先发默认对端 (与 UDP 行为一致), 仅在未配置时回退广播. NETIO.dll = 958,464 B 已部署 UNIPlayer + UPM |
