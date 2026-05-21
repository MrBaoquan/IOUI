# NETIO 插件

> IOUI 家族的网络通信插件, 以 Plugin Channel 为基础, 承载 GUI/Unity/跨机 之间的双向帧通信。

## 当前状态

- **一个 NETIO 实例只启用一种协议** (`udp | tcp | ws`), 由 `Config/NETIO/<index>/config.ini` 的 `protocol=` 决定
- 对外固定暴露两条通道:
  - `in` — 对端发给宿主的原始帧字节
  - `out` — 宿主写出的帧字节 (插件广播到所有已连接客户端)
- 帧格式 (不由本插件解析, 由宿主侧 C#/TS 处理):
  ```json
  { "type": "evt|req|ack", "name": "...", "id": 0, "data": {} }
  ```
- UDP 模式下保留老通道别名 `netio.udp.in / netio.udp.out` 供遗留项目使用

## 开发与实施

完整的架构决策、配置说明、代码改动清单与里程碑, 统一在工作区根文档:

> [../../docs/播控网络开发实施计划.md](../../docs/播控网络开发实施计划.md)

该文档是 NETIO / IODevice / CSharp Wrapper / CinemaControl 四个模块的唯一事实源,
其他历史文档 (NETIO播控通讯方案 / SocketIO化实施文档 / UNIPlayer通讯协议 / JSON_EXAMPLES 等) 已停用并删除。

## 源码结构

```
Source/
├── Module.def
├── release.cmd
├── Private/
│   ├── DllMain.cpp
│   ├── IOUI.cpp          ← 协议选择 & Plugin Channel 桥接
│   ├── NetIO.cpp         ← UDP Server (legacy)
│   ├── NetIoServers.hpp  ← IoRunner / 共享 io_context
│   ├── WsServer.hpp      ← WebSocket Server (Beast)
│   └── Volume.cpp
└── Public/
    ├── NetIO.h
    └── Volume.h
```
