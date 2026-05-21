# FXK 原始 UDP 协议说明

版本: v1.0.0  
日期: 2026-04-28  
适用对象: 直接对接 FXK 原始 UDP 端口的调试人员、插件维护者、协议适配开发者  
关联文档: `FXK_统一通道协议对接说明.md`

---

## 1. 文档目标

本文档描述的是 `FXK` 设备当前实际使用的 **原始 UDP 文本协议**，不是宿主侧统一 `DO / DI / AD` 通道协议。

两者关系如下:

- 宿主写统一通道协议
- `IOUI/FXK` 插件把统一通道翻译成 FXK 原始 UDP 文本
- FXK 设备把状态以原始 UDP 文本回传给插件
- 插件再把这些状态翻译成 `DI / AD / _event / in`

如果你的问题是“宿主应该写哪些标准通道”，请看 `FXK_统一通道协议对接说明.md`。  
如果你的问题是“FXK 设备 UDP 口到底收什么字符串、回什么字符串”，看本文即可。

---

## 2. 通信端口

配置文件位于:

- `IOUI/Config/FXK/config.ini`

当前使用的端口参数:

- `remote_ip`: FXK 设备 IP
- `platform_port`: FXK 平台控制端口
- `player_port`: 播放器控制端口
- `listen_port`: FXK 状态回传监听端口

默认值:

```ini
remote_ip=127.0.0.1
platform_port=5501
player_port=18888
listen_port=5502
```

说明:

- 宿主或插件向 `platform_port` 发送 FXK 平台控制文本
- 宿主或插件向 `player_port` 发送播放器相关文本
- FXK 设备向 `listen_port` 回传状态文本

---

## 3. 下行控制协议

FXK 当前使用 **纯文本 UDP 报文**，没有二进制帧头、长度字段、校验字段，也没有 JSON 封装。

### 3.1 姿态控制

姿态控制文本格式:

```text
yaw:<value> pitch:<value> roll:<value>
```

其中:

- `<value>` 为 `-1.0 .. 1.0` 之间的归一化浮点值
- 插件内部把宿主传来的工程角度按 `lim_pitch / lim_yaw / lim_roll` 做限幅归一化

示例:

```text
yaw:0.25 pitch:-0.40 roll:0.12
```

说明:

- 当前协议只包含 `yaw / pitch / roll`
- 当前 FXK 原始协议里没有 `duration / x / y / z / angle / speed_level` 字段

### 3.2 复位命令

复位文本:

```text
reset
```

说明:

- 插件当前按统一协议的 `DO[9]` 上升沿触发该文本
- FXK 原始协议本身不带额外参数

### 3.3 环境特效命令

特效控制文本格式:

```text
<effect>:on
<effect>:off
```

当前插件已使用的 effect 名:

- `water`
- `snow`
- `wind`
- `fog`
- `hot`
- `light`
- `vibrate`

示例:

```text
water:on
wind:off
light:on
```

说明:

- 当前原始协议是开关型控制，不带强度值
- 当前插件没有发现 FXK 返回独立的特效状态闭环报文，因此插件只能把“发送成功”视为插件侧确认态

### 3.4 播放器端口下行

插件暴露了 `player.out` 通道，它会把收到的文本 **原样转发** 到 `player_port`。

这意味着:

- `player_port` 的协议语义当前不由 `IOUI/FXK` 插件解释
- 插件只是做 UDP 文本透传
- 若要确认该端口上的业务语义，需要结合播放器端程序约定进一步补文档

---

## 4. 上行状态协议

FXK 当前上行状态同样采用 **纯文本 UDP 报文**。

插件当前实际解析的是门角度状态，文本按行拆分，每行形如:

```text
door1:<angle>
door2:<angle>
door3:<angle>
door4:<angle>
```

示例:

```text
door1:0
door2:270
door3:135
door4:0
```

说明:

- 当前插件只要遇到 `door1..door4` 这样的 key，就会把 value 解析成角度整数
- 多行文本使用换行分隔
- 未识别的行当前不会转成标准 `DI / AD`，但会原样通过 `in` 和 `_event.status` 上送给宿主

---

## 5. 插件内部对上行状态的翻译规则

### 5.1 门角度 -> 标准反馈

当前插件把 `door1` 当作主门标准反馈来源，并按以下规则转换:

- `AD[17] = door1` 当前角度
- `AD[16] = door1` 当前开门百分比
- `DI[35] = door_opened`
- `DI[36] = door_closed`
- `DI[37] = door_opening`
- `DI[38] = door_closing`

关键阈值:

- `door_open_threshold`: 判定 opened 的角度阈值，默认 `5`
- `kDoorClosedThreshold`: 判定 closed 的角度阈值，当前代码固定 `5`
- `kDoorFullyOpenAngle`: 百分比换算满量程，当前代码固定 `270`

百分比换算:

```text
door_position_percent = clamp(angle, 0, 270) * 100 / 270
```

### 5.2 原始上行 -> 宿主通道

插件会把收到的原始 UDP 文本做两路上送:

1. `in`
   用途: 原始文本透传给宿主

2. `_event` 中的 `status`
   用途: 结构化包裹原始文本，便于统一事件总线处理

示例:

```json
{
  "evt": "status",
  "data": {
    "payload": "door1:270\ndoor2:0"
  }
}
```

如果门状态发生迁移，插件还会追加:

- `state_changed`

当前模拟模式适合:

- UNIPlayer 联调
- IODevice 侧通道打通验证
- 门控流程演示
- 无实物条件下的基础冒烟测试

当前不覆盖:

- 全量 FXK 原始协议位段解释
- 所有历史特效/压杆命令的完整时序模拟
- 真实硬件延迟、丢包、异常状态的精细复刻

如果后续需要更高保真度，应继续把模拟层扩展为“命令解析 + 状态机 + 故障注入”的独立模块，而不是把所有逻辑堆进单次分支判断里。

---

## 5. 推荐联调方式

1. 在 `config.ini` 中开启 `simulate_device=1`
2. 打开 FXK 设备
3. 通过 `out` 通道发送开门命令，例如 `@order:pc.102010000`
4. 观察 `_event.ack` 是否返回
5. 观察 `state_changed` 是否按 `closed -> opening -> opened` 推进
6. 读取 `DI[35..38]` 和 `AD[16..17]` 验证门状态是否同步变化

如果这条链路正常，再切回 `simulate_device=0` 与真实设备对接，可把宿主侧逻辑最大限度保持不变。

示例:

```json
{
  "evt": "state_changed",
  "data": {
    "device": "door_1",
    "state": "opening",
    "progress": 35,
    "angle": 95
  }
}
```

---

## 6. 当前已确认的原始协议边界

当前根据 `IOUI/FXK/Source/Private/IOUI.cpp` 可以确认:

- 已确认的下行文本:
  - `yaw:<v> pitch:<v> roll:<v>`
  - `reset`
  - `water:on/off`
  - `snow:on/off`
  - `wind:on/off`
  - `fog:on/off`
  - `hot:on/off`
  - `light:on/off`
  - `vibrate:on/off`
- 已确认的上行字段:
  - `door1:<angle>`
  - `door2:<angle>`
  - `door3:<angle>`
  - `door4:<angle>`

当前尚未在插件代码中发现并固化的原始协议能力:

- 姿态执行完成回包
- 特效实际状态回包
- 强度型特效参数
- 门控之外的更多状态 key
- 二进制帧结构或校验机制

因此本文档描述的是 **当前插件代码已经明确实现和依赖的最小 FXK 原始 UDP 协议子集**。

---

## 7. 对接建议

如果你直接对接 FXK 原始 UDP 设备，建议遵守以下规则:

1. 不要把原始协议直接暴露给宿主编排层，优先通过 `IOUI/FXK` 插件走统一通道协议。
2. 如果必须做底层联调，先只验证本文档列出的最小文本集合。
3. 对上行报文保持宽容解析，允许未来增加新的 `key:value` 行。
4. 对下行姿态值先做限幅，不要直接发送超出 `-1..1` 范围的浮点数。
5. 若后续拿到 FXK 厂商完整协议手册，应以手册为准，并同步更新本文档。

这就是 FXK 当前原始 UDP 协议在仓库中的可验证落地版本。
