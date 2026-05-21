# FXK 统一通道协议对接说明

版本: v1.0.0  
日期: 2026-04-28  
适用插件: `IOUI/FXK`  
关联文档: `docs/动感平台统一通道协议约定.md`、`FXK_原始UDP协议说明.md`

---

## 1. 文档目标

本文档说明 `FXK` 插件如何落实统一动感平台通道协议，包括:

- 哪些标准 `DO / DI / AD` 通道已经落地
- 哪些能力当前仍未支持
- `_event / _capabilities / _rpc.req / _rpc.res` 在 FXK 中如何使用

结论:

- `FXK` 已按统一协议消费核心姿态 `DO[1..3]`、`reset`、以及环境特效 `DO[16..22]`
- `FXK` 当前不支持 `x / y / z / angle / speed_level` 的硬件侧执行
- `FXK` 当前门控反馈来自设备上行 UDP 状态，特效状态为插件侧“发送成功后的确认态”，不是独立硬件传感器反馈

---

## 2. 当前已落地的输出通道

### 2.1 核心姿态块

| 通道 | 名称        | FXK 实现状态 | 说明                        |
| ---- | ----------- | ------------ | --------------------------- |
| 0    | duration_ms | 保留未实现   | 当前不参与 UDP 控制文本     |
| 1    | pitch       | 已实现       | 按 `lim_pitch` 归一化后输出 |
| 2    | yaw         | 已实现       | 按 `lim_yaw` 归一化后输出   |
| 3    | roll        | 已实现       | 按 `lim_roll` 归一化后输出  |
| 4    | x           | 保留未实现   | 当前安全忽略                |
| 5    | y           | 保留未实现   | 当前安全忽略                |
| 6    | z           | 保留未实现   | 当前安全忽略                |
| 7    | angle       | 保留未实现   | 当前安全忽略                |

FXK 当前发送的姿态文本为:

```text
yaw:<-1..1> pitch:<-1..1> roll:<-1..1>
```

### 2.2 公共控制扩展块

| 通道 | 名称           | FXK 实现状态 | 说明                     |
| ---- | -------------- | ------------ | ------------------------ |
| 8    | speed_level    | 保留未实现   | 当前安全忽略             |
| 9    | reset          | 已实现       | 上升沿触发，发送 `reset` |
| 10   | emergency_stop | 未实现       | 当前安全忽略             |
| 11   | motion_enable  | 未实现       | 当前安全忽略             |

### 2.3 环境特效域

| 通道 | 名称    | FXK 实现状态 | UDP 文本         |
| ---- | ------- | ------------ | ---------------- |
| 16   | water   | 已实现       | `water:on/off`   |
| 17   | snow    | 已实现       | `snow:on/off`    |
| 18   | wind    | 已实现       | `wind:on/off`    |
| 19   | fog     | 已实现       | `fog:on/off`     |
| 20   | hot     | 已实现       | `hot:on/off`     |
| 21   | light   | 已实现       | `light:on/off`   |
| 22   | vibrate | 已实现       | `vibrate:on/off` |

---

## 3. 当前已落地的反馈通道

### 3.1 离散反馈 `DI`

当前已落地:

- `DI[0] = system_ready`
- `DI[1] = motion_enabled`
- `DI[2] = effect_enabled`
- `DI[16..22] = water_on .. vibrate_on`
- `DI[35] = door_opened`
- `DI[36] = door_closed`
- `DI[37] = door_opening`
- `DI[38] = door_closing`

说明:

- 门状态来自 FXK 设备回传 UDP 文本中的 `door1:<angle>` 解析结果。
- `DI[16..22]` 当前表示“插件侧发送成功后的确认态”，用于告诉宿主插件已接受特效开关命令；它不是独立硬件传感器的物理反馈。

### 3.2 连续反馈 `AD`

当前已落地:

- `AD[16] = door_position_percent`
- `AD[17] = door_angle`

说明:

- 当前 `FXK` 没有硬件返回姿态实际值，因此 `AD[0..9]` 中的实际姿态与运动进度暂未提供。
- 当前 `FXK` 没有独立返回特效强度，因此 `AD[32..39]` 暂未提供。

---

## 4. PluginChannel 落地

### 4.1 已支持的 channel

| channel         | 方向         | 用途                                 |
| --------------- | ------------ | ------------------------------------ |
| `in`            | 插件 -> 宿主 | FXK 原始 UDP 上行文本                |
| `out`           | 宿主 -> 插件 | 直接向 FXK 平台口发送自定义 UDP 文本 |
| `player.out`    | 宿主 -> 插件 | 向播放器口发送自定义 UDP 文本        |
| `_event`        | 插件 -> 宿主 | 结构化事件反馈                       |
| `_capabilities` | 双向         | 查询 FXK 能力声明                    |
| `_rpc.req`      | 宿主 -> 插件 | 请求能力信息                         |
| `_rpc.res`      | 插件 -> 宿主 | RPC 响应                             |

### 4.2 `_capabilities`

`_capabilities` 返回 FXK 的能力声明表，宿主可据此决定是否降级忽略未支持通道。

支持的 RPC topic:

- `plugin.capabilities`
- `motion.capabilities`
- `fxk.capabilities`

---

## 5. `_event` 事件语义

当前 FXK 会推送以下类型的结构化事件:

- `status`: 原始 UDP 上行状态包的转发包装
- `state_changed`: 例如门从 `closed -> opening -> opened` 的状态迁移
- `ack`: 插件已接受并成功发出某条控制命令

### 5.1 `ack` 示例

姿态命令接受:

```json
{
  "evt": "ack",
  "data": {
    "command": "motion.pose",
    "accepted": true,
    "data": {
      "pitch": 10,
      "yaw": -5,
      "roll": 3
    }
  }
}
```

特效命令接受:

```json
{
  "evt": "ack",
  "data": {
    "command": "effect.water",
    "accepted": true,
    "data": {
      "effect": "water",
      "state": "on"
    }
  }
}
```

说明:

- `ack` 表示插件已经接受并成功发送控制文本。
- `ack` 不代表设备已经完成动作，也不等价于独立硬件传感器确认。

---

## 6. 配置文件

配置文件位置:

- `IOUI/Config/FXK/config.ini`

关键参数:

- `remote_ip`: FXK 平台控制端地址
- `platform_port`: FXK 平台控制端口
- `player_port`: 播放器控制端口
- `listen_port`: FXK 状态监听端口
- `door_open_threshold`: 门达到打开态的角度阈值
- `lim_pitch / lim_yaw / lim_roll`: 姿态工程量归一化限幅

---

## 7. 当前未实现项

以下统一协议能力在 FXK 中当前仍保留未实现:

- `DO[0] duration_ms`
- `DO[4..7] x/y/z/angle`
- `DO[8] speed_level`
- `DO[10] emergency_stop`
- `DO[11] motion_enable`
- `DO[23+]` 更多环境特效与机构控制位
- `AD[0..9]` 姿态实际值与运动进度
- `AD[32..39]` 特效强度反馈

宿主侧应通过 `_capabilities` 读取能力声明，并对这些未实现项做安全降级。

---

## 8. 落地建议

当前推荐的宿主使用方式:

1. 打开 FXK 后先查询 `_capabilities`
2. 姿态控制只写 `DO[1..3]`
3. 复位只写 `DO[9]`
4. 4D 环境特效优先使用 `DO[16..22]`
5. 监听 `_event` 获取 `ack`、`state_changed` 和原始 `status`
6. 把 `DI[16..22]` 当作插件侧确认态，而不是独立硬件闭环态

这就是 FXK 当前对统一通道协议的实际落地边界。
