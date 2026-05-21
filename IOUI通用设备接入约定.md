# IOUI 通用设备接入约定

版本: v1.0.0  
日期: 2026-04-27  
适用范围: 所有遵循 `IOUI.h` 导出接口的设备插件  
适用对象: IOUI 插件开发者、IODevice 宿主接入方、后续新设备方案设计者

相关文档:

- `README.md`
- `MediaPipe插件接入样例.md`
- `MediaPipe插件最小C++骨架.md`
- `Config/NETIO/NETIO_Channel对接指南.md`
- `../docs/动感平台统一通道协议约定.md`

---

## 1. 文档目标

这份文档定义的不是某一个插件的私有协议，而是 **所有 IOUI 设备插件共同遵循的宿主接入约定**。

它回答的问题是:

- 一个设备要接入 IOUI，最少必须实现哪些 ABI 接口。
- `DO / DI / AD / PluginChannel / Streaming` 各自负责承载什么类型的数据。
- 激光测距、编码器、雷达、动感平台、MediaPipe 骨架这类完全不同的设备，应该怎样落到同一套 IOUI 约定里。

结论先行:

- **是的，所有遵循 IOUI 接口约定的设备，应该有一套通用接入规范。**
- 这套规范的核心不是“所有设备都必须长得一样”，而是“所有设备必须先归类，再把数据放进正确的数据面”。

---

## 2. IOUI 插件的统一宿主 ABI

所有 IOUI 插件首先都必须遵循公共头 `vendor/includes/IOUI.h` 中定义的导出接口。

### 2.1 基础生命周期接口

所有插件都必须实现:

- `Initialize()`
- `OpenDevice(uint8 deviceIndex)`
- `CloseDevice(uint8 deviceIndex)`

统一语义:

- `Initialize()` 只负责声明插件能力边界，例如 `InputCount / OutputCount / AxisCount`。
- `OpenDevice()` 负责按 `deviceIndex` 打开该逻辑设备实例。
- `CloseDevice()` 负责释放该实例相关资源。

强约束:

- 插件内部状态必须按 `deviceIndex` 隔离，不能把多个设备实例混成单例状态，除非设备天生只支持一个实例且代码里明确做了保护。
- `OpenDevice()` / `CloseDevice()` 必须幂等，重复调用不能导致崩溃。

### 2.2 基础控制与采样接口

所有插件都必须至少提供以下函数，即使暂时“不支持”，也应返回 `0` 或安全空实现:

- `SetDeviceDO(...)`
- `GetDeviceDO(...)`
- `GetDeviceDI(...)`
- `GetDeviceAD(...)`

可选增强接口:

- `GetDeviceAD_INT(...)`
- `RefreshStreamingData(...)`
- `WritePluginChannel(...)`
- `SetPluginChannelDispatcher(...)`

统一语义:

- `DO` 是宿主写给设备的低维控制面。
- `DI` 是设备返回给宿主的离散反馈面。
- `AD` 是设备返回给宿主的标量或低维连续值反馈面。
- `PluginChannel` 是结构化、可扩展、可变长度的数据面。
- `RefreshStreamingData` 是原始流式二进制数据面，主要用于旧式或高频裸流场景。

---

## 3. 五个数据面的职责边界

这是整个通用约定最核心的部分。

### 3.1 `DO` 低维控制面

`DO` 只承载 **低维、固定槽位、宿主主动下发的控制量**。

适合承载:

- 运动平台姿态命令
- 开关控制
- 调试开关
- 触发信号
- 速度级别 / 模式选择 / 复位标志

不适合承载:

- 大量结构化数据
- 多目标检测结果
- 骨架点云
- 图像帧
- 长文本 JSON

判定原则:

- 如果数据天然可以稳定映射到“固定若干个 short 槽位”，优先考虑 `DO`。
- 如果控制语义已经开始依赖可变字段、嵌套结构、topic 或版本扩展，就不应再塞进 `DO`。

### 3.2 `DI` 离散反馈面

`DI` 只承载 **布尔型 / 开关型 / 状态位型反馈**。

适合承载:

- ready / online / homed / alarm / busy
- 某路开关量状态
- 某个条件是否满足

不适合承载:

- 连续值
- 大范围整型
- 高维传感器数据

### 3.3 `AD` / `AD_INT` 标量反馈面

`AD` 承载 **标量或低维连续值**，是很多传感器类设备的主数据面。

适合承载:

- 距离
- 角度
- 速度
- 力度
- 百分比
- 少量固定维度的测量向量

`AD_INT` 适用场景:

- 数值范围超出 `short`
- 需要保留原始计数值
- 不希望人为缩放后写回 `short`

典型例子:

- 激光测距仪: `AD[0] = distance_mm`
- 绝对值编码器: `AD[0] = angle_deg`, `AD[1] = delta_deg`
- 调试统计: `AD[2] = fps`, `AD[3] = tracked_count`

不适合承载:

- 点云数组
- 多人骨架 33xN 关键点
- 每帧变长的识别结果

### 3.4 `PluginChannel` 结构化数据面

`PluginChannel` 用于承载 **结构化、可变长度、可扩展、需要 topic / 事件 / 请求响应能力的数据**。

在架构上，`PluginChannel` 更适合被看作“底层字节总线”，而不是直接暴露给业务层的最终模型。它解决的是：

- 插件和宿主之间如何交换任意格式的数据
- 数据是否按 `channelName` 分流
- 宿主如何订阅上行、写入下行

但业务层真正关心的，通常不是“某个 channel 上来了多少字节”，而是：

- 我是不是要发一个命令并等待结果
- 我是不是要订阅一个结构化事件
- 我是不是要消费一条命名消息或一条最新帧

因此推荐把 `PluginChannel` 再划分成两层语义：

- `Channel`：底层分发通道，负责把字节送到对的名字下
- `Message`：在通道之上的业务消息，负责表达 `topic/name/payload/contentType/target` 等语义

适合承载:

- JSON / protobuf / 自定义字节流
- 请求-响应
- 事件回调
- 多目标检测结果
- 骨架、手势、面部关键点
- 雷达 scan、点云、轮廓、聚类结果
- 能力声明、配置查询、运行时控制命令

结论:

- **凡是“不是固定低维 short/byte 槽位”的新型设备数据，默认优先考虑 PluginChannel。**

### 3.4.1 `Channel` 与 `Message` 的业务场景划分

如果从具体业务场景反推，`Channel` 和 `Message` 的边界应当是：

#### A. `Channel` 适合的场景

`Channel` 适合解决“传输面”问题，而不是直接承载最终业务语义。

典型场景:

- 插件需要暴露一个原始帧流，如网络桥接中的 `in / out`
- 插件需要提供调试抓包、原始字节镜像、协议透传
- 插件需要根据不同入口做底层路由，如 `_sendto` 这种“目标 + 原始帧”的写法
- 调试工具需要在不知道 DTO 的前提下直接发包/收包

这类场景下，调用方关心的是：

- 通道名是什么
- 数据是不是原始字节
- 什么时候订阅/解绑

#### B. `Message` 适合的场景

`Message` 适合解决“业务语义”问题。

典型场景:

- 宿主要发一个命令: `netio.self.update`、`mediapipe.start`
- 宿主要订阅一个事件: `peer_join`、`tracking_lost`
- 插件要上报一条最新快照: `sensor.body.landmarks`
- 插件要返回一个命令结果: `ok/errorCode/errorMessage/payload`

这类场景下，调用方关心的是：

- 消息名或 topic 是什么
- 载荷是什么格式
- 是 request / response / event / stream 中的哪一种
- 是否需要 target、metadata、latest-only、rate-hint 等策略

#### C. 一个简单判断规则

如果业务代码里必须手写 `channelName`、手工拼字节、手工维护订阅 id，说明你还停留在 `Channel` 层。

如果业务代码只需要表达“发请求 / 订阅事件 / 收消息”，而不关心底层 `_rpc.req`、`_event`、`sensor.*`、`vendor.*` 的分发细节，说明已经进入正确的 `Message` 层。

### 3.5 `RefreshStreamingData` 原始流面

`RefreshStreamingData` 保留给以下场景:

- 历史兼容接口已经在用裸二进制块
- 原始数据体积较大，且宿主就是要拿原始 buffer
- 设备协议天然是流块，不需要结构化 topic 分发

但对于所有新的结构化接入，建议优先使用 `PluginChannel`，不要把它再做成一套新的“私有流协议”。

---

## 4. 设备分类与推荐落位

### 4.1 执行器 / 板卡 / 动作设备

这类设备以“宿主下发控制”为主，设备反馈通常是状态位或少量过程量。

典型代表:

- 动感平台
- IO 板卡
- 继电器设备
- 串口控制器

推荐落位:

- 主控制面: `DO`
- 状态反馈: `DI`
- 连续反馈: `AD`
- 扩展事件 / 调试 / 高阶控制: `PluginChannel` 可选

### 4.2 标量传感器

这类设备以“每次采样得到少量固定数字”为主。

典型代表:

- 激光测距仪 `SLDS-D10`
- 绝对值编码器 `ENCODER-BH38`

推荐落位:

- 主输出面: `AD` / `AD_INT`
- 健康状态: `DI` 可选
- 控制面: `DO` 通常为空或只保留调试/校零/模式切换
- `PluginChannel`: 通常非必须

### 4.3 稠密传感器 / 感知设备

这类设备以“每帧返回大量结构化数据”为主。

典型代表:

- RPLIDAR
- MediaPipe Pose / Hands / Face
- 人体识别、目标检测、手势识别

推荐落位:

- 主输出面: `PluginChannel`
- 健康状态: `DI` 可选
- 少量统计量: `AD` 可选
- 原始高频 buffer: `RefreshStreamingData` 可选

这类设备 **不应强行把主体数据压缩进 `AD[0..N]`**，除非只是导出少量摘要值。

---

## 5. `DeviceInfo` 的声明规则

`DeviceInfo` 不是“物理引脚数量说明书”，而是“宿主读写这个插件时可见的数据边界声明”。

规则如下:

- `InputCount`: 表示宿主可读取的 `DI` 数量。
- `OutputCount`: 表示宿主可写入的 `DO` 数量。
- `AxisCount`: 表示宿主可读取的 `AD` 数量。

设计原则:

- 如果设备主要走 `PluginChannel`，`DeviceInfo` 可以很小，甚至 `0 / 0 / 0`。
- 如果设备有少量健康状态和摘要值，可以保留小规模 `DI / AD`。
- 不要为了“看起来强大”就把 `AxisCount` 设成一个没有实际语义边界的大数。

---

## 6. 新插件的通用推荐约定

### 6.1 基础 ABI 是强制的

所有插件都必须先满足 `IOUI.h` 的导出函数约定。

### 6.2 `PluginChannel` 对新插件是推荐项

并不是所有老板卡都必须实现 `PluginChannel`，但对所有新型设备，尤其是以下场景，建议默认实现:

- 结构化传感器
- 网络设备
- 感知算法设备
- 需要请求-响应或事件订阅的插件

### 6.3 新插件建议支持的保留 channel

对所有新插件，建议逐步统一以下保留 channel:

- `_capabilities`
- `_event`
- `_rpc.req`
- `_rpc.res`

它们分别用于:

- 能力声明
- 结构化事件
- 通用请求
- 通用响应

这四个保留 channel 不属于 NETIO 私有，而应视为 IOUI 新插件的通用推荐数据面约定。

### 6.4 建议沉淀到通用代码库的部分

对于所有新插件都会重复出现、且不绑定具体设备协议的代码，建议沉淀到 `vendor/includes` 这样的通用代码区。

适合沉淀的内容:

- 保留 channel 常量: `_capabilities`、`_event`、`_rpc.req`、`_rpc.res`
- `SetPluginChannelDispatcher` 的绑定与保存逻辑
- 上行 payload 的基础派发封装
- 字节缓冲区到文本 payload 的小工具函数

不建议沉淀的内容:

- 具体设备的 JSON schema
- 具体 topic 名和业务语义
- 串口 / UDP / 相机 / MediaPipe / 雷达的采集与解码逻辑

当前仓库已经新增 `vendor/includes/IOUIChannelHelper.hpp` 作为这类通用 helper 的起点。

### 6.5 宿主侧改造方向: 从 Raw Channel 收口到标准 Message API

如果目标是让 `C#` 设备扩展层不再直接知道 `WritePluginChannel / BindPluginChannel / UnbindPluginChannel`，那么仅靠当前的三件套还不够：

- `QueryPluginCapabilities(...)`
- `SendPluginRequest(...)`
- `BindPluginEvent(...)`

它们只覆盖了：

- `_capabilities`
- `_rpc.req / _rpc.res`
- `_event`

但还没有覆盖“任意命名消息 / 流消息 / latest-only 数据流”这一层。因此推荐把 `IODevice` 的插件数据面演进成三层：

#### A. 标准控制面

- `QueryPluginCapabilities(...)`
- `SendPluginRequest(...)`
- `BindPluginEvent(...)`
- `UnbindPluginEvent(...)`

适用于:

- 能力查询
- 请求-响应
- 结构化状态事件

#### B. 标准消息面

IODevice 已提供一组不直接暴露 raw channel 的通用接口：

```cpp
int SendPluginMessage(const char* messageName, const PluginMessage& message);
int BindPluginMessage(const char* messageName, std::function<void(const PluginMessage&)> handler);
int UnbindPluginMessage(int handlerId);
```

对应托管层可暴露为:

```csharp
int SendPluginMessage(string messageName, string payloadJson);
int SendPluginMessage(string messageName, byte[] payloadJson);
int BindPluginMessage(string messageName, Action<string> handler);
int BindPluginMessage(string messageName, Action<string, byte[]> handler);
int UnbindPluginMessage(int handlerId);
```

适用于:

- `sensor.*` 最新帧
- `control.*` 非标准控制命令
- `vendor.*` 厂商私有扩展
- 对业务层隐藏具体 `channelName`

#### C. 底层 raw channel 面

- `WritePluginChannel(...)`
- `BindPluginChannel(...)`
- `UnbindPluginChannel(...)`

仍然保留，但建议定位为：

- IOUI 插件 ABI / native C++ substrate
- `IODevice` 内部桥接能力
- 调试工具能力
- 极少数必须直接处理原始字节流的高级用法

不再作为公开 `C# façade` API 提供，也不建议作为普通 `C#` 业务扩展 API 的主路径。

### 6.6 迁移策略

建议按以下顺序迁移，而不是一次性删除 raw channel：

1. 保留现有 raw ABI，不破坏现有插件实现。
2. 先把 `_capabilities / _rpc / _event` 三件套继续统一到所有新插件。
3. 在 `IODevice` 增加标准消息面 API，用于承接自定义消息和流消息。
4. 把 `NETIO` 的 `_self`、部分 `_sendto` 命令式语义、后续 `MediaPipe` 的 `sensor.*` 消费优先迁到消息面。
5. 把 raw channel API 从 `C# public façade` 逐步降为 `internal` 或 debug-only surface。

最终目标不是删除 `PluginChannel` 这个能力，而是让业务层不再直接面向 raw channel 编程。

### 6.7 应用层调用示例

下面给一个“应用层业务服务 + 宿主侧端口适配”的示例，目的是说明：

- 应用层只表达业务动作，不直接操作 raw channel
- `IODevice` 当前已经提供的 `QueryPluginCapabilities / SendPluginRequest / BindPluginEvent` 足以承接大部分控制面业务
- 后续如果补齐 `SendPluginMessage / BindPluginMessage`，应用层接口形状可以保持基本不变，只需要替换端口适配实现

示例场景：应用启动后接管 `NETIO` 的 peer 生命周期与本机身份设置。

```csharp
using System;
using System.Collections.Generic;
using System.Linq;
using System.Text;
using System.Text.Json;
using System.Threading;
using System.Threading.Tasks;
using IOToolkit.Facades;

public sealed record NetIoPeer(string Id, string Name, string Remote);
public sealed record NetIoPeerEvent(string Id, string Name, string Remote);
public sealed record NetIoSelfInfo(string Name, string Role);

public interface INetIoControlPort
{
	string QueryCapabilitiesJson(int timeoutMs = 1000);
	Task<IReadOnlyList<NetIoPeer>> GetPeersAsync(CancellationToken cancellationToken = default);
	Task SetSelfAsync(NetIoSelfInfo self, CancellationToken cancellationToken = default);
	int SubscribePeerJoined(Action<NetIoPeerEvent> handler);
	int SubscribePeerLeft(Action<NetIoPeerEvent> handler);
	void UnsubscribeEvent(int handlerId);
}

public sealed class NetIoControlPort : INetIoControlPort
{
	private readonly IODevice _device;

	public NetIoControlPort(IODevice device)
	{
		_device = device ?? throw new ArgumentNullException(nameof(device));
	}

	public string QueryCapabilitiesJson(int timeoutMs = 1000)
	{
		var caps = _device.QueryPluginCapabilities(timeoutMs);
		return caps ?? "{}";
	}

	public Task<IReadOnlyList<NetIoPeer>> GetPeersAsync(CancellationToken cancellationToken = default)
	{
		cancellationToken.ThrowIfCancellationRequested();

		var responseJson = _device.SendPluginRequest("netio.peers", "{}", 1000);
		var peers = JsonSerializer.Deserialize<List<NetIoPeer>>(responseJson) ?? new List<NetIoPeer>();
		return Task.FromResult<IReadOnlyList<NetIoPeer>>(peers);
	}

	public Task SetSelfAsync(NetIoSelfInfo self, CancellationToken cancellationToken = default)
	{
		cancellationToken.ThrowIfCancellationRequested();

		var requestJson = JsonSerializer.Serialize(new
		{
			name = self.Name,
			role = self.Role,
		});

		_device.SendPluginRequest("netio.self.update", requestJson, 1000);
		return Task.CompletedTask;
	}

	public int SubscribePeerJoined(Action<NetIoPeerEvent> handler)
	{
		return _device.BindPluginEvent("peer_join", (_, payloadBytes) =>
		{
			var payload = Encoding.UTF8.GetString(payloadBytes ?? Array.Empty<byte>());
			var evt = JsonSerializer.Deserialize<NetIoPeerEvent>(payload);
			if (evt != null)
			{
				handler(evt);
			}
		});
	}

	public int SubscribePeerLeft(Action<NetIoPeerEvent> handler)
	{
		return _device.BindPluginEvent("peer_leave", (_, payloadBytes) =>
		{
			var payload = Encoding.UTF8.GetString(payloadBytes ?? Array.Empty<byte>());
			var evt = JsonSerializer.Deserialize<NetIoPeerEvent>(payload);
			if (evt != null)
			{
				handler(evt);
			}
		});
	}

	public void UnsubscribeEvent(int handlerId)
	{
		_device.UnbindPluginEvent(handlerId);
	}
}

public sealed class NetIoPeerApplicationService : IDisposable
{
	private readonly INetIoControlPort _port;
	private readonly Dictionary<string, NetIoPeer> _peerMap = new(StringComparer.OrdinalIgnoreCase);
	private int _peerJoinSubscriptionId = -1;
	private int _peerLeaveSubscriptionId = -1;

	public NetIoPeerApplicationService(INetIoControlPort port)
	{
		_port = port ?? throw new ArgumentNullException(nameof(port));
	}

	public IReadOnlyCollection<NetIoPeer> Peers => _peerMap.Values.ToArray();

	public async Task StartAsync(CancellationToken cancellationToken = default)
	{
		var capabilitiesJson = _port.QueryCapabilitiesJson();
		EnsureNetIoIsReady(capabilitiesJson);

		await _port.SetSelfAsync(new NetIoSelfInfo("motion-host", "controller"), cancellationToken);

		var peers = await _port.GetPeersAsync(cancellationToken);
		ReplacePeers(peers);

		_peerJoinSubscriptionId = _port.SubscribePeerJoined(OnPeerJoined);
		_peerLeaveSubscriptionId = _port.SubscribePeerLeft(OnPeerLeft);
	}

	public bool HasPeer(string peerId)
	{
		return _peerMap.ContainsKey(peerId);
	}

	private static void EnsureNetIoIsReady(string capabilitiesJson)
	{
		using var doc = JsonDocument.Parse(string.IsNullOrWhiteSpace(capabilitiesJson) ? "{}" : capabilitiesJson);

		if (!doc.RootElement.TryGetProperty("plugin", out _))
		{
			throw new InvalidOperationException("NETIO capabilities are missing required plugin metadata.");
		}
	}

	private void ReplacePeers(IEnumerable<NetIoPeer> peers)
	{
		_peerMap.Clear();

		foreach (var peer in peers)
		{
			_peerMap[peer.Id] = peer;
		}
	}

	private void OnPeerJoined(NetIoPeerEvent evt)
	{
		_peerMap[evt.Id] = new NetIoPeer(evt.Id, evt.Name, evt.Remote);
		Console.WriteLine($"[NETIO] peer joined: {evt.Name} ({evt.Remote})");
	}

	private void OnPeerLeft(NetIoPeerEvent evt)
	{
		_peerMap.Remove(evt.Id);
		Console.WriteLine($"[NETIO] peer left: {evt.Name} ({evt.Remote})");
	}

	public void Dispose()
	{
		if (_peerJoinSubscriptionId >= 0)
		{
			_port.UnsubscribeEvent(_peerJoinSubscriptionId);
			_peerJoinSubscriptionId = -1;
		}

		if (_peerLeaveSubscriptionId >= 0)
		{
			_port.UnsubscribeEvent(_peerLeaveSubscriptionId);
			_peerLeaveSubscriptionId = -1;
		}
	}
}
```

这个示例里有两个关键点：

- `NetIoControlPort` 负责把 `IODevice` 的接口翻译成业务可用的动作，这是“宿主侧端口适配层”
- `NetIoPeerApplicationService` 才是“应用层业务逻辑”，它关心的是“启动时做什么、缓存 peer、订阅生命周期事件”，而不是 `_rpc.req` 或 `_event` 的底层细节

如果后续 `IODevice` 增加标准 `message` API，那么推荐只替换 `INetIoControlPort` 的实现；`NetIoPeerApplicationService` 这样的应用层代码应尽量不变。

下面再给三个更轻量的“用户使用层”示例，只展示调用逻辑，不展开完整 DTO 设计。

说明:

- 这几段示例默认宿主侧已经提供标准 `message` 面 API
- 如果当前 `IODevice` 还没补齐 `BindPluginMessage(...)`，可以先在适配层内部桥接 raw channel，但应用层写法建议保持这种形状
- `messageName/topic` 以插件 `capabilities` 实际声明为准，下面的 `sensor.*` 名称主要用于表达推荐模式

#### 6.7.1 获取体感数据

适合“人体骨架 / 姿态摘要 / 体感状态”这类应用层消费逻辑。

```csharp
using System;
using System.Text.Json;
using IOToolkit.Facades;

public sealed record BodyTrackingSummary(bool Tracked, float Confidence, int BodyCount);

public sealed class BodySenseUseCase : IDisposable
{
	private readonly IODevice _device;
	private int _subscriptionId = -1;

	public BodySenseUseCase(IODevice device)
	{
		_device = device;
	}

	public void Start()
	{
		_subscriptionId = _device.BindPluginMessage("sensor.tracking.summary", payloadJson =>
		{
			var summary = JsonSerializer.Deserialize<BodyTrackingSummary>(payloadJson);
			if (summary == null)
				return;

			Console.WriteLine($"Tracked={summary.Tracked}, Confidence={summary.Confidence}, BodyCount={summary.BodyCount}");
		});
	}

	public void Dispose()
	{
		if (_subscriptionId >= 0)
		{
			_device.UnbindPluginMessage(_subscriptionId);
			_subscriptionId = -1;
		}
	}
}
```

#### 6.7.2 获取 MediaPipe 数据

适合“启动算法 + 订阅关键点结果”这类调用逻辑。

```csharp
using System;
using IOToolkit.Facades;

public sealed class MediaPipePoseUseCase : IDisposable
{
	private readonly IODevice _device;
	private int _poseSubscriptionId = -1;

	public MediaPipePoseUseCase(IODevice device)
	{
		_device = device;
	}

	public void Start()
	{
		_device.SendPluginRequest("mediapipe.start", "{\"stream\":\"pose\"}");

		_poseSubscriptionId = _device.BindPluginMessage("sensor.pose.landmarks", payloadJson =>
		{
			Console.WriteLine($"pose frame => {payloadJson}");
		});
	}

	public void Stop()
	{
		_device.SendPluginRequest("mediapipe.stop", "{}");
	}

	public void Dispose()
	{
		if (_poseSubscriptionId >= 0)
		{
			_device.UnbindPluginMessage(_poseSubscriptionId);
			_poseSubscriptionId = -1;
		}
	}
}
```

#### 6.7.3 获取雷达数据

适合“启动扫描 + 订阅最新一帧 scan/点云结果”这类调用逻辑。

```csharp
using System;
using IOToolkit.Facades;

public sealed class RadarScanUseCase : IDisposable
{
	private readonly IODevice _device;
	private int _scanSubscriptionId = -1;

	public RadarScanUseCase(IODevice device)
	{
		_device = device;
	}

	public void Start()
	{
		_device.SendPluginRequest("radar.start", "{\"mode\":\"normal\"}");

		_scanSubscriptionId = _device.BindPluginMessage("sensor.radar.scan", payloadJson =>
		{
			Console.WriteLine($"radar scan => {payloadJson}");
		});
	}

	public void Stop()
	{
		_device.SendPluginRequest("radar.stop", "{}");
	}

	public void Dispose()
	{
		if (_scanSubscriptionId >= 0)
		{
			_device.UnbindPluginMessage(_scanSubscriptionId);
			_scanSubscriptionId = -1;
		}
	}
}
```

这三个示例的重点只有一条：应用层代码只做“启动、订阅、消费、停止”，不要再自己拼 `channelName + byte[]`。

---

## 7. MediaPipe 接入建议

详细 JSON 结构、`_capabilities`、`_event` 与 `_rpc.req/_rpc.res` 示例，见 `MediaPipe插件接入样例.md`。如果要直接起一个插件原型，可继续看 `MediaPipe插件最小C++骨架.md`。

MediaPipe 不是传统 IO 板卡，也不是低维执行器，而是 **感知类结构化数据设备**。

所以它在 IOUI 里的推荐落位应当是:

### 7.1 主数据面

主数据通过 `PluginChannel` 输出，而不是强行映射到 `AD`。

推荐 channel 命名示例:

- `sensor.pose.landmarks`
- `sensor.hands.landmarks`
- `sensor.face.landmarks`
- `sensor.face.blendshapes`
- `sensor.body.mask`
- `sensor.tracking.summary`

### 7.2 建议保留的低维摘要

如果宿主需要快速轮询少量统计值，可以额外提供:

- `DI[0] = online`
- `DI[1] = camera_ready`
- `DI[2] = tracking_active`
- `AD[0] = fps`
- `AD[1] = tracked_person_count`
- `AD[2] = primary_pose_confidence * 1000`

但这些只能是摘要，不应替代主数据面。

### 7.3 建议支持的请求能力

MediaPipe 类插件可以通过 `_rpc.req` 提供运行时控制，例如:

- `mediapipe.start`
- `mediapipe.stop`
- `mediapipe.set_options`
- `mediapipe.list_streams`
- `mediapipe.reset`

### 7.4 为什么不建议强塞进 `AD`

以 Pose 为例，单个人体 33 个关键点，每个点至少需要:

- `x`
- `y`
- `z`
- `visibility`

这已经是 `33 * 4 = 132` 个值，还不包含多人、时间戳、跟踪 ID、置信度、额外属性。

这类数据天然是:

- 变长
- 结构化
- 多目标
- 版本可能演进

因此必须使用 `PluginChannel` 作为主协议。

---

## 8. 设备接入判定表

| 设备类型          | 主输出面        | 可选输出面                    | 主控制面               | 备注             |
| ----------------- | --------------- | ----------------------------- | ---------------------- | ---------------- |
| 动感平台 / 执行器 | `DI + AD`       | `PluginChannel`               | `DO`                   | 低维命令驱动     |
| 激光测距仪        | `AD`            | `DI`                          | 无或极少 `DO`          | 标量传感器       |
| 绝对值编码器      | `AD`            | `DI`                          | 无或极少 `DO`          | 标量传感器       |
| RPLIDAR           | `PluginChannel` | `AD` / `RefreshStreamingData` | 少量 `DO` 调试         | 稠密感知数据     |
| NETIO             | `PluginChannel` | `DI / AD` 可选                | `PluginChannel + DO`   | 网络桥接插件     |
| MediaPipe         | `PluginChannel` | `AD` 摘要 / `DI` 状态         | `_rpc.req` / 少量 `DO` | 感知类结构化设备 |

---

## 9. 插件开发检查清单

新设备接入 IOUI 时，建议按以下顺序检查:

1. 先确认该设备属于“执行器 / 标量传感器 / 稠密感知设备”哪一类。
2. 先设计数据面，再写代码，不要一上来就把所有数据塞进 `AD`。
3. 定义清楚 `DeviceInfo` 的真实边界。
4. 明确哪些值走 `DI`，哪些值走 `AD`，哪些值走 `PluginChannel`。
5. 如果实现 `PluginChannel`，建议至少补齐 `_capabilities`。
6. 对需要事件或请求响应的插件，再补 `_event`、`_rpc.req`、`_rpc.res`。
7. 所有不支持的基础接口都要安全返回，不能崩溃或写越界。

---

## 10. 最终原则

IOUI 的通用约定可以总结为一句话:

**低维、固定槽位、宿主轮询友好的数据走 `DO / DI / AD`；结构化、可变长、需要扩展和交互的数据走 `PluginChannel`。**

因此:

- 编码器、测距仪这类设备，主协议仍然是 `AD`。
- 动感平台这类设备，主协议仍然是 `DO / DI / AD`。
- MediaPipe、Lidar、人体感知这类新型设备，主协议应当是 `PluginChannel`。

这就是所有 IOUI 设备共同遵循的通用接入约定。
