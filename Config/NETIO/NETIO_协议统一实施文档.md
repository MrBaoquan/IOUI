# NETIO 协议统一实施文档

> 版本: v1.2.0
> 日期: 2026-04-22
> 适用范围: IODevice / IOToolkit / NETIO / UNIPlayer / CinemaControl
>
> **v1.2.0 变更 (与实现对齐)**
>
> - 明确边界: IOToolkit 出站远程 IO 控制统一走 frame 协议; legacy 协议仅保留入站兼容
> - C# `NetIOChannelExtensions.*` 已全部改为直接发 `io.*` frame, 不再经过 OAxis_240-248 链路
> - `config.ini: io_outbound_dialect` 仅控制 C++ `SetDeviceDO` 板卡通道出站, **不再影响 C# 扩展 API**
> - `SetRemoteAxis(value)` 不再做 `*1000` 放大, 原值直接进入 `io.set_ad` 的 `channels`
> - `SetRemoteAddress(ip, port)` 语义统一: 三协议 (udp/ws/tcp) 均将地址存为该设备默认定向目标
>   (后续 `SetRemoteKeyDown/Up/Axis/EmitNetEvent/ZeroRemote*` 自动改走 `_sendto`), 未设置时走 `out` 广播/扇出
> - 阶段实施进度: P1/P2/P3 已完成 (C++ + C# 均已合入并 Release 编译通过)
>   前置文档:
> - `IOUI/Config/NETIO/NETIO_架构及使用文档.md`
> - `docs/播控全链路架构文档.md`

本文档回答的问题不是“旧协议要不要废弃”，而是：

- IOToolkit 接口层保持不变的前提下，是否应该把内部发送统一到新协议。
- 旧协议是否只保留为兼容入口。
- 新协议要不要补齐远程 DI/AD/DO 控制语义。
- 这件事应该怎样分阶段实施，才能兼顾存量业务和新业务。

---

## 一、结论

结论是：**应该进行协议统一，但统一的是内部主协议和语义模型，不是立刻删除旧协议兼容能力。**

推荐方向：

1. **IOToolkit 对外接口保持不变**。
2. **IOToolkit 现有远程 IO 接口内部改为优先发送新协议**。
3. **NETIO 入站同时兼容旧协议和新协议**。
4. **旧协议只保留为兼容输入格式和必要的兼容发送格式**。
5. **新协议补齐远程 IO 控制语义，使其既能承载业务事件，也能承载虚拟 IO 设备控制。**

这条路线的核心价值是：

- 用户调用 IOToolkit 接口时无感知。
- 老程序直接发 UDP 旧协议时仍然可用。
- 新系统统一收敛到一套主协议，避免长期双轨并行带来的维护成本。

---

## 二、当前现状

当前系统里实际上存在两类通信业务：

### 2.1 远程 IO / 板卡控制类

特点：

- 更接近“网络虚拟 IO 设备”模型。
- 目标是远端 DI / AD / DO 通道控制。
- 典型接口:
  - `SetRemoteKeyDown`
  - `SetRemoteKeyUp`
  - `SetRemoteAxis`
  - `EmitNetEvent`
  - `ZeroRemoteDI`
  - `ZeroRemoteAD`

当前 wire protocol：

```json
{
  "id": 123,
  "evt": "SetDI",
  "msg": "",
  "data": {
    "12": "1"
  }
}
```

### 2.2 业务消息通信类

特点：

- 更接近 GUI / Unity / 多端协作消息总线。
- 支持 `evt / req / ack`。
- 支持 `AckTo(srcSid)`、多客户端隔离、定向回包。
- 典型命令:
  - `play`
  - `pause`
  - `load_film`
  - `list_films`
  - `back_to_idle`

当前 wire protocol：

```json
{
  "type": "req",
  "name": "list_films",
  "id": 1,
  "data": {}
}
```

### 2.3 当前问题

两类业务都合理，但长期维持两套主协议存在几个问题：

- 用户和开发者需要同时理解两套 JSON 协议。
- IOToolkit 内部语义分裂，远程 IO 和业务消息各走一套实现链路。
- 新系统（Web / UNIPlayer / 多端节点）天然更适合新协议，但远程 IO 控制仍停留在旧协议。
- 后续想做统一的网络调试、网关转发、录制回放、鉴权、压测时，两套协议成本明显更高。

---

## 三、为什么建议统一

### 3.1 不统一接口，只统一内部主协议

这是最重要的设计原则。

**不建议改 IOToolkit 接口层**，原因如下：

- 现有用户已经形成稳定心智。
- 大量历史业务已经依赖这些接口。
- `SetRemoteKeyDown`、`SetRemoteAxis` 这类名字对于板卡/展项用户来说很直观。

因此，不应该让用户从：

- `SetRemoteKeyDown(button)`

迁移成：

- `Emit("io.set_di", ... )`

用户不应该直接承受协议升级成本。

### 3.2 统一内部主协议的收益

如果内部统一到新协议，收益主要体现在：

- 远程 IO 控制和业务消息都能走同一套 `evt / req / ack` 能力模型。
- 后续日志、抓包、调试、能力协商、转发网关、权限控制都可以统一处理。
- 多端系统不再需要区分“这一条是老 Event 协议，另一条是新 Frame 协议”。
- 后续若要做协议版本管理，也只需要维护一套主协议。

---

## 四、旧协议是否有优势字段需要保留

结论：**旧协议有值得保留的语义，但不必原样保留字段结构。**

### 4.1 旧协议的优势

旧协议形态：

```json
{
  "id": 123,
  "evt": "SetDI",
  "msg": "",
  "data": {
    "12": "1"
  }
}
```

其优势主要有三点：

1. **事件名语义非常贴近远程 IO 控制**
   - `SetDI`
   - `SetAD`
   - `SetAll`
   - `ZeroDI`
   - `ZeroAD`

2. **`data` 是稀疏通道表**
   - 很适合表达“只修改若干个通道”
   - 对远程 IO 控制很自然

3. **`msg` 可以承载附加说明**
   - 虽然当前很多场景为空，但它代表“人类可读附加信息”的位置

### 4.2 哪些应该保留

建议保留的不是原字段名，而是这些语义：

- 保留“远程 IO 控制事件类别”
- 保留“稀疏通道字典”模型
- 保留“附加消息/原因文本”能力

### 4.3 哪些不需要照搬

不建议继续照搬的字段：

- `evt`
- `msg`

原因：

- 新协议已经有 `name`
- 附加消息更适合进入 `data.reason` / `data.message` / `meta`

---

## 五、新协议需要如何优化

如果要让新协议真正成为统一主协议，建议补齐“远程 IO 控制命名空间”。

### 5.1 推荐命名空间

建议新增保留事件名：

- `io.set_di`
- `io.set_ad`
- `io.set_all`
- `io.zero_di`
- `io.zero_ad`
- `io.zero_all`

如果未来需要更细粒度能力，还可以保留：

- `io.set_do`
- `io.pulse_di`
- `io.batch`

### 5.2 推荐 payload 结构

#### `io.set_di`

```json
{
  "type": "evt",
  "name": "io.set_di",
  "data": {
    "channels": {
      "12": 1,
      "13": 0
    }
  }
}
```

#### `io.set_ad`

```json
{
  "type": "evt",
  "name": "io.set_ad",
  "data": {
    "channels": {
      "3": 512,
      "4": 1024
    }
  }
}
```

#### `io.zero_di`

```json
{
  "type": "evt",
  "name": "io.zero_di",
  "data": {}
}
```

#### `io.pulse_di`（可选增强）

```json
{
  "type": "evt",
  "name": "io.pulse_di",
  "data": {
    "channels": {
      "12": 1
    },
    "duration_ms": 50
  }
}
```

### 5.3 `msg` 对应能力如何保留

建议在新协议里不用顶层 `msg`，而改为：

```json
{
  "type": "evt",
  "name": "io.set_di",
  "data": {
    "channels": {
      "12": 1
    },
    "message": "manual trigger"
  }
}
```

也就是说：

- 旧协议 `msg`
- 映射为新协议 `data.message`

这样语义保留了，但协议结构保持统一。

---

## 六、旧协议与新协议映射表

### 6.1 事件名映射

| 旧协议 `evt` | 新协议 `name` | 说明             |
| ------------ | ------------- | ---------------- |
| `SetDI`      | `io.set_di`   | 远程 DI 稀疏写入 |
| `SetAD`      | `io.set_ad`   | 远程 AD 稀疏写入 |
| `SetAll`     | `io.set_all`  | DI/AD 混合写入   |
| `ZeroDI`     | `io.zero_di`  | 远程 DI 置零     |
| `ZeroAD`     | `io.zero_ad`  | 远程 AD 置零     |
| `ZeroAll`    | `io.zero_all` | 所有远程通道置零 |

### 6.2 字段映射

| 旧协议字段 | 新协议字段      | 处理方式                                     |
| ---------- | --------------- | -------------------------------------------- |
| `id`       | 不强依赖        | evt 场景可忽略，req/ack 场景由新协议自身提供 |
| `evt`      | `name`          | 按事件名映射表转换                           |
| `msg`      | `data.message`  | 若非空则保留                                 |
| `data`     | `data.channels` | 通道字典迁移到 `channels`                    |

### 6.3 示例映射

旧协议：

```json
{
  "id": 25,
  "evt": "SetDI",
  "msg": "manual",
  "data": {
    "12": "1"
  }
}
```

新协议：

```json
{
  "type": "evt",
  "name": "io.set_di",
  "data": {
    "channels": {
      "12": 1
    },
    "message": "manual"
  }
}
```

---

## 七、推荐实施方案

### 7.1 总体策略

采用“**接口不变、内部统一、双协议兼容**”策略。

也就是：

- IOToolkit 现有接口签名保持不变。
- IOToolkit 内部发送优先使用新协议。
- NETIO 入站同时识别旧协议和新协议。
- 老协议只保留兼容入口，不再作为未来新增能力的主协议。

### 7.2 IOToolkit 层 (已实施, 与当前代码对齐)

IOToolkit 接口保持不变：

- `SetRemoteKeyDown` / `SetRemoteKeyUp`
- `SetRemoteAxis`
- `EmitNetEvent`
- `ZeroRemoteDI` / `ZeroRemoteAD`
- `SetRemoteAddress`

实现策略 (v1.2.0 定稿):

- **内部固定发送新协议 `io.*` frame**, C# 扩展层统一经 `SendPluginMessage("netio.frame.out" 或 "netio.frame.sendto", <frame>)` 下发.
- **不再写 OAxis_240-248**. 即 IOToolkit 层不再保留旧协议降级通道.
- `SetRemoteAddress(ip, port)` 把地址存为该设备私有状态 `DefaultTarget`,
  后续 IO 控制帧自动走 `_sendto` 定向到该地址;
  未调用时走 `out` 广播/扇出 (三协议语义一致).
- `SetRemoteAxis(value)` **原值下发**, 不再 `*1000`. 对端 `GetDeviceAD` 读取到的 short 值即为发送值.
- `SetEventMode / GetEventMode` 保留签名仅为兼容显式 OAxis 写法 (`SetEventMode + SetDO(OAxis_xx) + DOImmediate`),
  新 API 不再经过它们.

对用户来说:

- API 签名不变
- 语义层面唯一可见差异: `SetRemoteAxis` 不再 `*1000` (需要时由用户在调用侧自己放大)
- 不再有 "降级发旧协议" 的 C# 端开关

### 7.3 NETIO 插件层

插件入站处理建议改为：

1. 先判断是否是新协议 `Frame { type, name, ... }`
2. 若不是，再尝试解析旧协议 `Event { id, evt, msg, data }`
3. 旧协议解析成功后，立即转换为统一内部语义对象
4. 后续处理链路统一只面对内部语义对象

即：

- **不要让老协议继续主导内部逻辑**
- 老协议只是“兼容输入格式”

### 7.4 内部统一语义模型

建议在插件内部抽象出统一动作对象，例如：

- `IoSetDiAction`
- `IoSetAdAction`
- `IoSetAllAction`
- `IoZeroDiAction`
- `IoZeroAdAction`
- `BusinessEventAction`
- `BusinessRequestAction`
- `BusinessAckAction`

这样：

- 新协议进来 → 解析成这些对象
- 旧协议进来 → 也转换成这些对象

后续所有逻辑只处理统一语义对象。

---

## 八、出站策略 (最终版 v1.2.0)

出站分两条独立路径, 语义不同, 请勿混淆.

### 8.1 C# IOToolkit 扩展 API (上层业务)

**固定走 frame, 无方言开关.**

- 对应方法: `SetRemoteKeyDown/Up/Axis`, `EmitNetEvent`, `ZeroRemoteDI/AD`
- 实现: `SendPluginMessage("netio.frame.out"|"netio.frame.sendto", <io.* frame>)`
- 不读 `config.ini.io_outbound_dialect`

### 8.2 C++ 插件 `SetDeviceDO` 板卡通道 (IODevice DO 写入链路)

保留三种方言, 由 `config.ini: io_outbound_dialect` 控制:

| 值       | 含义                                                     |
| -------- | -------------------------------------------------------- |
| `legacy` | 只发旧 `{id,evt,msg,data}` (默认, 兼容存量老 UDP 主机)   |
| `frame`  | 只发新 `{type,name:"io.*",data:{channels}}`              |
| `auto`   | 同一事件先发 legacy 再发 frame 各一份 (迁移期, 流量翻倍) |

此开关仅影响 `SetDeviceDO(...)` 这条链路 — 也就是通过 `IODevice.SetDO(OAxis_xxx, ...) + DOImmediate()` 写板卡通道时的出站. 上层 C# 扩展 API 不经过此路径.

### 8.3 推荐默认值

- C# 扩展 API — 无选项, 统一 frame.
- C++ `SetDeviceDO` — 默认保留 `legacy` 以兼容存量直发 UDP 客户端; 全新部署可改为 `frame`; 混合环境过渡期用 `auto`.

---

## 九、风险与收益评估

### 9.1 收益

| 收益         | 说明                                           |
| ------------ | ---------------------------------------------- |
| 统一主协议   | 后续新业务不再继续扩散旧协议                   |
| 接口层稳定   | 用户无需重学 IOToolkit 接口                    |
| 兼容存量业务 | 老 UDP 主机和历史程序不必立刻改造              |
| 更易扩展     | 后续网关、录制回放、权限、调试工具可以统一建设 |
| 语义一致     | 远程 IO 控制与业务消息都纳入统一通信框架       |

### 9.2 风险

| 风险                         | 说明                   | 缓解                           |
| ---------------------------- | ---------------------- | ------------------------------ |
| 新旧协议双栈维护期变长       | 过渡期内部复杂度上升   | 内部统一语义对象，避免双逻辑链 |
| 新协议 IO 语义设计不当       | 会导致不如旧协议直观   | 用 `io.*` 命名空间显式表达     |
| 默认发送策略切换引发兼容问题 | 旧设备可能不识别新协议 | 默认先保守，逐步推进 `frame`   |
| 历史直发 UDP 客户端不可控    | 无法立即升级           | 插件入站保留旧协议解析         |

---

## 十、节点 DI/AD 控制是否公开及其风险

### 10.1 当前事实

从当前 NETIO 实现看，**节点 DI/AD 控制在网络层默认是“可达即可控”风险模型**。

原因是：

- 当前未看到真正的鉴权机制（auth/token/ACL/allowlist）。
- `_self` / `_hello` / `role` 目前主要用于 peer 身份描述和发现，不是权限校验依据。
- 只要对端能够连上 ws/tcp，或能向 UDP 端口发包，理论上就能发控制帧。

这意味着如果把 `io.set_di / io.set_ad / io.set_all / io.zero_*` 作为统一主协议的一部分直接开放，默认就是：

- **任何能接入该节点 NETIO 端口的对端，都可能拥有远程 IO 控制能力。**

### 10.2 这件事有没有风险

有，而且是实质性风险，不是文档层面的“理论问题”。

主要风险包括：

1. **误操作风险**

- Web GUI、调试工具、脚本、临时测试程序若连到错误节点，可能直接改写远端 DI/AD。

2. **越权风险**

- 某些节点本来只应接收业务消息，例如 `play / status_changed`，不应允许直接控制板卡通道。

3. **安全风险**

- 若 ws/tcp 端口暴露在不受控网络中，对端无需鉴权即可尝试发控制指令。

4. **系统耦合风险**

- 一旦所有节点默认都开放 `io.*` 控制，后续节点角色边界会变得模糊，任何节点都可能变成“远程板卡控制入口”。

5. **调试与生产边界混淆**

- 现场调试常需要“临时可控”，但生产环境往往需要“最小暴露面”。如果没有权限边界，调试便利性会直接变成生产风险。

### 10.3 结论

**不建议把每个节点的 DI/AD 控制默认公开。**

更合理的设计是：

- 新协议具备表达 `io.*` 控制的能力。
- 但节点是否接受 `io.*`，应由节点策略决定，而不是协议默认决定。

也就是说：

- 协议层面允许表达远程 IO 控制。
- 节点层面默认拒绝，按需开放。

### 10.4 推荐的开放模型

建议采用“**默认关闭，按角色/配置开放**”模型。

最小建议如下：

1. **业务消息面默认开放**

- `play / pause / list_films / status_changed` 这类业务命令按当前业务需要开放。

2. **IO 控制面默认关闭**

- `io.set_di / io.set_ad / io.set_all / io.zero_*` 默认不接受。

3. **按节点配置开启 IO 控制面**

- 只有明确承担“网络虚拟 IO 设备”角色的节点，才启用 `io.*` 入站控制。

4. **按来源进一步收敛**

- 即使节点开启了 `io.*`，也建议只接受特定来源：
  - 指定 sid
  - 指定 IP
  - 指定 peer role/name/tags

### 10.5 推荐的配置方向

建议后续在 NETIO 配置层增加这类能力开关：

```ini
[default]
# 是否接受新协议远程 IO 控制命令
allow_io_control=0

# 是否接受旧协议 Event(SetDI/SetAD...) 入站控制
allow_legacy_io_event=1

# 允许的来源类型: any | inbound | outbound
io_control_source_scope=inbound

# 可选: 允许的来源 IP / 名称 / 标签
# io_control_allow_ips=127.0.0.1,192.168.1.20
# io_control_allow_names=MainController
# io_control_allow_tags=control,master
```

说明：

- `allow_io_control=0` 是推荐默认值。
- `allow_legacy_io_event=1` 可作为迁移期兼容开关。
- 后续再逐步推进“新协议为主、老协议兼容”。

### 10.6 推荐的内部处理顺序

当插件收到一条 `io.*` 或老 `SetDI/SetAD` 入站控制时，建议按以下顺序判定：

1. 解析协议成功
2. 转成统一内部语义对象
3. 判断该节点是否允许 IO 控制面
4. 判断来源是否在允许范围内
5. 再执行远程 DI/AD 写入

注意：

- **权限判定必须发生在“统一语义对象”层，而不是散落在新旧协议分支里。**
- 否则新旧协议会各自长出一套权限逻辑，后面一定失控。

### 10.7 `_hello / _self / role` 能不能直接当权限依据

不建议单独依赖它们。

原因：

- 当前这些字段本质上是“自报身份”。
- 如果没有额外校验，它们更适合做路由、展示、发现，不适合单独作为安全凭据。

因此更稳妥的做法是：

- `IP / sid / 连接方向` 做硬边界
- `name / tags / role` 做软约束或可观测信息

### 10.8 最终建议

关于“每个节点的 DI/AD 控制是不是公开”的最终建议是：

- **协议能力要统一支持。**
- **节点控制面不要默认公开。**
- **NETIO 必须提供显式的开放开关和来源约束。**

也就是说，统一协议这件事可以推进，但必须把“控制面暴露”视为安全边界问题，而不是只当成协议设计问题。

---

## 十一、分阶段实施进度

### 阶段 P1: 文档与语义定稿 ✅ 已完成

- 新协议 `io.*` 命名空间定稿
- 老协议到新协议的映射表定稿
- 出站策略 (C# frame-only / C++ 三方言) 定稿
- IO 控制面开放模型定稿 (默认关闭, 按配置开放)

### 阶段 P2: 插件入站双协议解析 ✅ 已完成

实现位置: `IOUI/NETIO/Source/Private/IOUI.cpp`

- `TryIoFrameToEvent` — io.\* frame → 内部 `Event` 模型
- `IoNameToLegacyEvt` / `LegacyEvtToIoName` — 双向映射
- `HandleInboundText` — 双协议合一入口, 统一入 `pendingInbound` 队列
- `IsIoControlAllowed` — 统一权限判定 (allow_io_control / allow_legacy_io_event / scope / ip/name/tag 白名单)

### 阶段 P3: IOToolkit 远程 IO 接口改走新协议发送 ✅ 已完成

实现位置: `IODevice/IODevice_CSharp_Wrapper/IOToolkit/Extensions/NetIOExtensions.cs`

- `NetIOChannelExtensions` 全部方法改走 `SendPluginMessage("netio.frame.out"|"netio.frame.sendto", <io.* frame>)`
- 新增 `IoCtrlState` 私有状态 (ConditionalWeakTable 挂在 IODevice 上), 承载 `DefaultTarget`
- `SetRemoteAddress` 三协议语义统一, 不再写 OAxis_241-245
- `SetRemoteAxis` 取消 `*1000` 放大
- `IODevice_CSharp_Wrapper.dll` Release/x64 编译通过, 0 警告 0 错误

### 阶段 P4: 联调与灰度 ⏳ 待执行

验证矩阵:

- 老 UDP 直发程序 → UNIPlayer/节点: 旧协议入站路径通
- 新 GUI / UNIPlayer / 节点互联 → 新协议 frame 路径通
- 未开放 IO 控制面的节点对 `io.*` / 旧 `SetDI/SetAD` 指令应明确拒绝
- `SetRemoteAddress` 定向发送在 ws/tcp/udp 三协议下均生效

### 阶段 P5: 老协议降级为兼容层 ⏳ 待推进

目标:

- 保留 C++ 入站双协议兼容 (不删除)
- 文档和新增能力全部只围绕 `io.*` frame 展开
- C++ `SetDeviceDO` 的 `io_outbound_dialect` 默认值在现场条件成熟后由 `legacy` 改为 `frame`

---

## 十二、最终边界声明 (v1.2.0)

本次协议统一升级后, IOToolkit 的协议边界固化为:

1. **IOToolkit 接口层不动** — 公开方法签名全部保留.
2. **IOToolkit 出站远程 IO 控制统一走 frame 协议** — C# 扩展 API 内部不再生成任何 legacy 帧.
3. **legacy 协议仅保留入站兼容** — 由 NETIO 插件 `TryIoFrameToEvent` 逆向路径 + `allow_legacy_io_event` 开关管理.
4. **C++ `SetDeviceDO` 板卡通道出站** 保留三方言选择 (`io_outbound_dialect`), 与 C# 扩展 API 解耦.
5. **节点 DI/AD 控制面默认关闭**, 必须由 `allow_io_control` + 来源白名单显式开放.

一句话: **新协议是主协议, 老协议只做入站翻译.**

这既符合你当前存量业务现实，也符合后续 NETIO 作为统一网络虚拟 IO 设备层的发展方向。
