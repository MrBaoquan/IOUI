# NETIO 网络通信模块

## 概述

NETIO 是一个基于 UDP 的网络通信模块，用于实现设备之间的事件驱动通信。该模块支持点对点通信、广播通信以及心跳机制，适用于分布式设备控制系统。

## 核心特性

- **UDP 通信**: 使用 Boost.Asio 实现高效的 UDP 网络通信
- **事件驱动**: 基于 JSON 格式的事件消息传递
- **广播支持**: 支持 UDP 广播发现机制
- **心跳机制**: 自动广播设备在线状态
- **双端口监听**: 主服务端口 + 活动请求端口
- **事件队列管理**: 支持事件类型分类、数量限制和批量处理

---

## 网络协议规范

### 1. 端口配置

| 端口类型 | 默认端口 | 说明 |
|---------|---------|------|
| **主服务端口** | `20000 + deviceIndex` | 每个设备实例的主通信端口 |
| **广播端口** | `21000` | 用于广播心跳消息的固定端口 |
| **活动请求端口** | `22000` | 用于接收 netio-admin 主动探测请求 |

**示例**:
- 设备 0: 主服务端口 `20000`
- 设备 1: 主服务端口 `20001`
- 所有设备共享广播端口 `21000` 和活动请求端口 `22000`

---

### 2. 消息格式

所有消息均采用 **JSON** 格式，基本结构如下：

```json
{
  "id": 12345,
  "evt": "事件类型",
  "msg": "提示消息",
  "data": {
    "key1": "value1",
    "key2": "value2"
  }
}
```

#### 字段说明

| 字段 | 类型 | 必填 | 说明 |
|-----|------|-----|------|
| `id` | `int` | 是 | 事件唯一标识符，自动递增（范围: 0-999999） |
| `evt` | `string` | 是 | 事件类型名称，用于区分不同消息类型 |
| `msg` | `string` | 否 | 附加消息或描述信息 |
| `data` | `object` | 否 | 事件数据，键值对形式 |

---

### 3. 事件类型定义

#### 3.1 设备控制事件

##### SetAll - 设置所有通道
设置设备的所有输入/输出通道值。

**示例**:
```json
{
  "id": 1,
  "evt": "SetAll",
  "msg": "",
  "data": {
    "0": "1",      // 通道 0 设置为 1
    "1": "0",      // 通道 1 设置为 0
    "5": "100",    // 通道 5 设置为 100
    "11": "750"    // 通道 11 设置为 750
  }
}
```

##### SetDI - 设置数字输入
仅设置数字输入通道（Digital Input）。

**示例**:
```json
{
  "id": 2,
  "evt": "SetDI",
  "msg": "",
  "data": {
    "0": "1",      // DI通道 0 设置为高电平
    "5": "0"       // DI通道 5 设置为低电平
  }
}
```

##### SetAD - 设置模拟输入
设置模拟输入通道（Analog Input），通常用于传递模拟量数据。

**示例**:
```json
{
  "id": 3,
  "evt": "SetAD",
  "msg": "",
  "data": {
    "0": "512",    // AD通道 0 设置为 512
    "1": "1024",   // AD通道 1 设置为 1024
    "11": "750"    // AD通道 11 设置为 750（音量控制：750/1000 = 75%）
  }
}
```

**特殊通道说明**:
- **通道 11**: 用于系统音量控制，值范围 `0-1000`，计算公式: `音量 = 值 / 1000`

##### ZeroAll - 清零所有通道
清空所有通道的值。

**示例**:
```json
{
  "id": 4,
  "evt": "ZeroAll",
  "msg": "",
  "data": {}
}
```

##### ZeroDI - 清零数字输入
清空所有数字输入通道。

**示例**:
```json
{
  "id": 5,
  "evt": "ZeroDI",
  "msg": "",
  "data": {}
}
```

##### ZeroAD - 清零模拟输入
清空所有模拟输入通道。

**示例**:
```json
{
  "id": 6,
  "evt": "ZeroAD",
  "msg": "",
  "data": {}
}
```

---

#### 3.2 心跳与发现事件

##### Heartbeat - 心跳广播
设备定期向广播端口 `21000` 发送心跳消息，声明自己的在线状态。

**广播示例**:
```json
{
  "id": 100,
  "evt": "Heartbeat",
  "msg": "Active Heartbeat",
  "data": {
    "ip_0": "192.168.1.100_20000",    // 本机 IP_端口
    "ip_1": "10.0.0.50_20000",        // 多网卡情况下的其他 IP
    "process_name": "IOUITester"      // 进程名称
  }
}
```

**字段说明**:
- `ip_N`: 本机网卡 IP 地址与主服务端口的组合，格式为 `IP_PORT`
- `process_name`: 当前进程名称（不含路径和扩展名）

**配置参数** (`config.ini`):
```ini
[default]
heartbeat_interval=5    # 心跳间隔（秒），0 表示禁用自动广播
```

##### HeartbeatAck - 心跳响应
接收到 `Heartbeat` 请求后的响应消息，发送至活动请求端口 `22000`。

**响应示例**:
```json
{
  "id": 101,
  "evt": "HeartbeatAck",
  "msg": "Active",
  "data": {
    "ip_0": "192.168.1.100",
    "ip_1": "10.0.0.50",
    "process_name": "IOUITester"
  }
}
```

---

#### 3.3 系统响应事件

##### response - 通用响应
用于确认消息接收状态，表示服务端已成功处理请求。

**成功响应**:
```json
{
  "id": 200,
  "evt": "response",
  "msg": "ok",
  "data": {}
}
```

**错误响应**:
```json
{
  "id": 201,
  "evt": "response",
  "msg": "JSON parse error: unexpected character...",
  "data": {}
}
```

##### error - 错误事件
消息解析失败或异常时生成的事件。

**示例**:
```json
{
  "id": 202,
  "evt": "error",
  "msg": "Invalid JSON format",
  "data": {}
}
```

---

### 4. 通信模式

#### 4.1 点对点通信

通过 `sendEvent()` 方法向指定 IP 和端口发送事件。

**C++ 代码示例**:
```cpp
Event event;
event.evt = "SetDI";
event.data["0"] = "1";
event.data["5"] = "0";

netIO->sendEvent(event, "192.168.1.100", "20001");
```

**网络流程**:
```
客户端 (192.168.1.50)  ->  [UDP 192.168.1.100:20001]  ->  服务端
                        ->  [SetDI 事件]
服务端                  ->  [response: ok]            ->  客户端
```

---

#### 4.2 广播通信

通过 `sendBroadcast()` 方法向局域网所有设备广播消息。

**C++ 代码示例**:
```cpp
Event event;
event.evt = "ZeroAll";
netIO->sendBroadcast(event, "21000");
```

**网络流程**:
```
客户端  ->  [UDP 255.255.255.255:21000]  ->  局域网所有监听设备
         ->  [ZeroAll 广播]
```

---

#### 4.3 心跳机制

##### 主动广播（定期）
设备每隔 `heartbeat_interval` 秒自动广播心跳。

**触发时机**:
- 在 `GetDeviceDI()` 中自动检查时间间隔
- 调用 `checkAndBroadcastHeartbeat()`

**代码实现**:
```cpp
if (ctx.heartbeatIntervalSeconds > 0) {
    netIO->checkAndBroadcastHeartbeat("Active Heartbeat", ctx.heartbeatIntervalSeconds);
}
```

##### 被动响应（即时）
设备监听端口 `22000`，接收 netio-admin 的主动探测请求后立即响应。

**流程**:
```
netio-admin  ->  [UDP 22000: Heartbeat]     ->  NETIO 设备
NETIO 设备   ->  [UDP 回源: HeartbeatAck]  ->  netio-admin
```

---

### 5. 特殊通道定义

在 `SetDeviceDO()` 中，部分通道具有特殊功能：

| 通道编号 | 用途 | 数据类型 | 说明 |
|---------|------|---------|------|
| **240** | `funcChannel` | `short` | 功能 ID（0=SetAll, 1=SetDI, 2=SetAD, 10=ZeroAll, 11=ZeroDI, 12=ZeroAD） |
| **241** | IP地址段1 | `short` | 目标 IP 第一段（为 0 时使用默认配置） |
| **242** | IP地址段2 | `short` | 目标 IP 第二段 |
| **243** | IP地址段3 | `short` | 目标 IP 第三段 |
| **244** | IP地址段4 | `short` | 目标 IP 第四段 |
| **245** | `portChannel` | `short` | 目标端口（为 0 时使用默认配置） |
| **246** | 自定义发送标识 | `short` | >= 1 时启用自定义通道发送 |
| **247** | 自定义通道号 | `short` | 自定义数据的通道编号 |
| **248** | 自定义通道值 | `short` | 自定义数据的值 |
| **250** | `systemCtrlChannel` | `short` | 系统控制开关（1=启用，0=禁用） |

**系统控制通道（启用 systemCtrlChannel=1 后生效）**:

| DI 通道 | 功能 | 说明 |
|---------|------|------|
| **9** | 音量+ | 值为 1 时增加系统音量 |
| **10** | 音量- | 值为 1 时降低系统音量 |
| **11** | 静音 | 1=静音，0=取消静音 |

| AD 通道 | 功能 | 说明 |
|---------|------|------|
| **11** | 音量设置 | 值范围 0-1000，音量百分比 = 值/1000 |

---

### 6. 事件队列管理

#### 6.1 事件存储机制

- **双队列结构**:
  - `event_queue_`: 所有事件的时序队列
  - `event_map_`: 按事件类型分类的映射表

- **事件限制**: 通过 `setEventLimit()` 设置特定事件类型的最大数量
  ```cpp
  netIO->setEventLimit("SetAxis", 60);  // 最多保留 60 个 SetAxis 事件
  ```

#### 6.2 事件获取方法

##### popEvent() - 弹出单个事件
```cpp
Event event;
if (netIO->popEvent(event)) {
    // 处理事件
}
```

##### popEvent(evtName) - 按类型弹出
```cpp
Event event;
if (netIO->popEvent(event, "SetDI")) {
    // 处理 SetDI 事件
}
```

##### popEvents() - 批量弹出
```cpp
std::vector<Event> events;
if (netIO->popEvents(events, "SetAD", 255)) {
    // 处理最多 255 个 SetAD 事件
}
```

##### peekEvent() - 查看不弹出
```cpp
Event event;
if (netIO->peekEvent(event)) {
    // 查看下一个事件但不移除
}
```

---

### 7. 配置文件

**路径**: `Config/NETIO/config.ini`

```ini
[default]
# 心跳广播间隔（秒），0 表示禁用
heartbeat_interval=5

# 默认远程地址
remote_ip=127.0.0.1
remote_port=20001

[device_0]
# 设备 0 的特定配置（覆盖 default）
remote_ip=192.168.1.100
remote_port=20000

[device_1]
# 设备 1 的特定配置
remote_ip=192.168.1.101
remote_port=20001
heartbeat_interval=10
```

**配置优先级**: `device_N` > `default`

---

## 使用示例

### 初始化设备

```cpp
// 打开设备 0，监听端口 20000
int result = OpenDevice(0);
if (result == 1) {
    // 设备初始化成功
}
```

### 发送控制指令

```cpp
short DOStatus[255] = {0};

// 设置 DI 通道 0 为高电平
DOStatus[0] = 1;

// 设置功能 ID 为 1（SetDI）
DOStatus[240] = 1;

// 设置目标 IP: 192.168.1.100
DOStatus[241] = 192;
DOStatus[242] = 168;
DOStatus[243] = 1;
DOStatus[244] = 100;

// 设置目标端口: 20001
DOStatus[245] = 20001;

SetDeviceDO(0, DOStatus);
```

### 接收事件

```cpp
BYTE DIStatus[255] = {0};
short ADStatus[255] = {0};

// 接收数字输入事件
if (GetDeviceDI(0, DIStatus)) {
    // DIStatus 已更新
}

// 接收模拟输入事件
if (GetDeviceAD(0, ADStatus)) {
    // ADStatus 已更新
}
```

### 关闭设备

```cpp
CloseDevice(0);
```

---

## 错误处理

### 常见错误类型

1. **JSON 解析错误**
   - 触发 `error` 事件，msg 包含具体错误信息
   - 自动回复 `response` 事件通知发送方

2. **网络异常**
   - Socket 关闭错误（`operation_aborted`, `bad_descriptor`）
   - 接收线程自动退出

3. **配置错误**
   - UDP 服务创建失败时 `isServiceCreated()` 返回 `false`
   - `OpenDevice()` 返回 `0`

---

## 线程安全

- **互斥锁保护**:
  - `map_mutex_`: 保护 `event_map_` 和 `event_limits_`
  - `queue_mutex_`: 保护 `event_queue_`
  
- **原子操作**:
  - `running_`: 控制线程运行状态
  - `stop_requested_`: 停止信号
  - `Event::id_counter`: 事件 ID 生成器

- **双线程架构**:
  - `receive_thread_`: 主服务端口消息接收
  - `active_receive_thread_`: 活动请求端口消息接收

---

## 依赖库

- **Boost.Asio**: 网络通信库
- **nlohmann/json**: JSON 解析库
- **mINI**: INI 配置文件解析库
- **Windows API**: 进程名获取、音量控制

---

## 注意事项

1. **UDP 特性**: 无连接协议，不保证消息送达，适用于实时性要求高但可容忍丢包的场景
2. **广播限制**: 广播消息仅在同一局域网内有效
3. **端口占用**: 确保 `20000+N`、`21000`、`22000` 端口未被占用
4. **JSON 格式**: 所有消息必须严格符合 JSON 规范
5. **事件队列**: 高频事件需设置合理的 `eventLimit` 防止内存溢出
6. **编码格式**: 进程名使用 UTF-8 编码，配置文件支持 GBK

---

## 协议版本

- **当前版本**: v2.x.y
- **协议制定日期**: 2025-12-22
- **维护者**: MrBaoquan

---

## 附录

### A. 完整消息示例

**设置多通道并指定目标**:
```json
{
  "id": 1001,
  "evt": "SetAll",
  "msg": "",
  "data": {
    "0": "1",
    "1": "0",
    "5": "100",
    "10": "1",
    "11": "500"
  }
}
```

**心跳广播（多网卡）**:
```json
{
  "id": 2001,
  "evt": "Heartbeat",
  "msg": "Active Heartbeat",
  "data": {
    "ip_0": "192.168.1.100_20000",
    "ip_1": "10.0.0.50_20000",
    "ip_2": "172.16.0.10_20000",
    "process_name": "MyApplication"
  }
}
```

### B. 事件流程图

```
[客户端] --SetDI--> [UDP:20000] --解析--> [事件队列] --popEvent--> [GetDeviceDI] --> [应用]
   |                                           |
   |<--response--                              |
   |                                           |
   |--Heartbeat--> [UDP:21000] --广播--> [所有设备]
   |
   |<--Heartbeat-- [UDP:22000] <--探测请求-- [netio-admin]
   |--HeartbeatAck-->
```

---

**文档生成时间**: 2025-12-22  
**适用模块版本**: NETIO v2.x.y
