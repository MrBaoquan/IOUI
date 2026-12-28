/** Copyright (c) 2018 Hefei And Technology Co.,Ltd
 *  Author: MrBaoquan
 *  CreateTime: 2018-5-16 10:44
 *  Email: mrma617@gmail.com
 */
#include <stdlib.h>
#include <vector>
#include <map>
#include <algorithm>
#include <string>
#include <cstring>
#include <memory>
#include <mutex>
#include <chrono>
#include <unordered_map>
#include "IOUI.h"
#include "IOUIChannelHelper.hpp"
#include "NetIO.h"
#include "mIni/mini/ini.h"
#include "Paths.hpp"
#include "Util.hpp"
#include "NetIoServers.hpp"
#include "HubRelay.hpp"

namespace dh = DevelopHelper;

DeviceInfo devInfo;
IOUI_API DeviceInfo *IOUI_CALL Initialize()
{
	devInfo.InputCount = 255;
	devInfo.OutputCount = 255;
	devInfo.AxisCount = 255;
	return &devInfo;
}

IOUI_API int IOUI_CALL SetPluginRuntimeRoot(const char *runtimeRoot)
{
	if (!runtimeRoot || runtimeRoot[0] == '\0')
		return 0;
	dh::Paths::Instance().SetRuntimeRoot(runtimeRoot);
	return 1;
}

// 定义设备上下文结构体，统一管理设备相关状态与配置
//
// 单实例单协议: protocol = udp | tcp | ws, 由 Config/NETIO[/<idx>]/config.ini 决定.
//  - udp  : 纯 legacy SetDI/GetDI 模式, 兼容老项目, 不暴露 Plugin Channel 桥
//  - tcp  : 帧模式, NDJSON 行分帧; 暴露固定通道 "in" / "out"
//  - ws   : 帧模式, WebSocket 文本帧; 暴露固定通道 "in" / "out"
// 通道名固定为 "in" / "out", 不再暴露协议相关别名.
struct DeviceContext
{
	std::shared_ptr<NetIO> netIO; // 仅在 protocol=udp 时创建
	std::vector<short> lastDOStatus;
	Event event;
	netio_hub::HubRelay hubRelay;

	std::string protocol = "udp"; // udp | tcp | ws

	int heartbeatIntervalSeconds = 5; // UDP 专有, 0 关闭
	// 出站对端列表 (三协议通用): 仅 `remotes=h:p,h:p,...` 配置源.
	//   · UDP    : "out" 无目标发送时逐个 sendRaw 扇出
	//   · WS/TCP : OpenDevice 阶段为每条地址 SpawnOutbound*, 加入 outbound 注册表
	std::vector<std::pair<std::string, uint16_t>> remotes;

	int listen_port = 0;		 // WS/TCP 监听端口 (ws 默认 9600, tcp 默认 9700)
	std::string ws_path = "/ws"; // WS 专有, 仅文档/展示

	// —— 通用插件通道 (仅 ws/tcp 模式启用) —— //
	ioui::PluginChannelBinding channelBinding;

	// —— IO runner (供 WS / TCP 共享) —— //
	std::unique_ptr<netio_servers::IoRunner> ioRunner;
	std::unique_ptr<netio_servers::BeastWsServer> wsServer;	 // 仅 protocol=ws
	std::unique_ptr<netio_servers::AsioTcpServer> tcpServer; // 仅 protocol=tcp

	// —— WS/TCP 下的 DI/AD 通道入站事件队列 —— //
	// 对端若发来 JSON 形如 {"evt":"SetDI|SetAD|Zero*|SetAll","data":{...}},
	// 插件会把它解码为 Event 放进 pendingInbound, 供 GetDeviceDI/GetDeviceAD 消费.
	// 这样 DI/AD 通道 API 在 ws/tcp 下与 udp 行为一致.
	std::deque<Event> pendingInbound;
	std::mutex pendingInboundMutex;

	// —— Peer 注册表 (阶段 1: ws/tcp server 端; udp / outbound client 后续阶段补) —— //
	// sid 为 server 端 session 对象指针字符串化 (与 Broadcast/SendTo 使用的 sid 一致).
	// role: "inbound" 对端主动连入, "outbound" 本节点主动连出, "udp" udp 来源.
	struct PeerInfo
	{
		std::string sid;
		std::string protocol; // "ws" | "tcp" | "udp"
		std::string addr;	  // "ip:port"
		std::string role;	  // "inbound" | "outbound" | "udp"
		std::string name;	  // 对端自报, 未报则为空
		std::vector<std::string> tags;
		int64_t sinceMs = 0;	// 加入时刻 (ms since epoch)
		int64_t lastSeenMs = 0; // 最近一次收到报文的时刻
	};
	std::unordered_map<std::string, PeerInfo> peers;
	std::mutex peersMutex;

	// —— 插件 → 宿主 RPC 转换表: 对端发来的 NetFrame req 转为 _rpc.req 后,
	// 需记录 requestId → srcSid 以便 RespondChannelRequest 回写 _rpc.res 时
	// 能定向发送 NetFrame ack 给原 peer.
	//
	// requestId 使用 "p:" 前缀以区分于宿主发起的 RPC.
	struct PendingPeerRequest
	{
		std::string srcSid;		// peer session id
		std::string originalId; // 对端原始的 NetFrame.id (不带前缀)
		std::string topic;		// NetFrame.name
		int64_t deadlineMs = 0; // 超时心跳点; 超过则主蝮已丢应答, 需主动回 NetFrame ack
	};
	std::unordered_map<std::string, PendingPeerRequest> pendingPeerRequests;
	std::mutex pendingPeerRequestsMutex;
	// pending RPC 容量与超时阈值 (防主蝮不应答导致 map 无限增长).
	static constexpr size_t kMaxPendingPeerRequests = 1024;
	static constexpr int64_t kPendingPeerRequestTtlMs = 30000;
	int64_t lastPendingPeerSweepMs = 0;

	// —— 阶段 2/3: 出站 client 池 + 自身标识 + udp peer 超时 —— //
	std::unordered_map<std::string, std::shared_ptr<netio_servers::BeastWsClient>> outboundWs;	// key = "ip:port"
	std::unordered_map<std::string, std::shared_ptr<netio_servers::AsioTcpClient>> outboundTcp; // key = "ip:port"
	std::string selfName;																		// SetSelfName / _self
	std::vector<std::string> selfTags;
	std::string selfRole = "peer";
	int peerTimeoutMs = 15000; // udp peer 超时, 0 关闭
	int64_t lastPeerSweepMs = 0;

	// —— 协议统一 v2: IO 控制面网关 & 出站方言 —— //
	// 详见 IOUI/Config/NETIO/NETIO_协议统一实施文档.md
	// ioOutboundDialect:
	//   legacy — 只发旧 Event {id,evt,msg,data} (默认, 兼容存量对端)
	//   frame  — 只发新 NetFrame {type:evt,name:io.*,data:{channels}}
	//   auto   — 两种各发一份 (迁移期, 代价是流量翻倍)
	std::string ioOutboundDialect = "legacy";
	// 是否接受新协议 io.* 远程 IO 控制入站 (默认关闭, 即任意对端默认不能控制本机 DI/AD)
	bool allowIoControl = false;
	// 是否接受旧协议 Event (SetDI/SetAD/...) 入站控制 (默认开启, 兼容老客户端)
	bool allowLegacyIoEvent = true;
	// IO 控制帧来源范围: any | inbound | outbound
	std::string ioControlSourceScope = "any";
	// 可选来源白名单 (空=不限; 三维度间 AND)
	std::vector<std::string> ioAllowIps;
	std::vector<std::string> ioAllowNames;
	std::vector<std::string> ioAllowTags;
};

// 固定通道名: 不再暴露协议相关别名
static constexpr const char *kChannelIn = "in";
static constexpr const char *kChannelOut = "out";

// 保留通道名
static constexpr const char *kChannelPeers = "_peers";						// 请求 peers 快照
static constexpr const char *kChannelHub = "_hub";						// Hub 中继: payload = JSON {target,payload,ttlMs,idempotencyKey}
static constexpr const char *kChannelSendTo = "_sendto";					// 定向发送: payload = "ip:port\n<frame>"
static constexpr const char *kChannelSelf = "_self";						// 设置自身 name/tags/role: payload = JSON
static constexpr const char *kChannelEvent = ioui::ReservedChannels::Event; // 插件→宿主 事件推送: JSON
static constexpr const char *kChannelCapabilities = ioui::ReservedChannels::Capabilities;
static constexpr const char *kChannelRpcReq = ioui::ReservedChannels::RpcRequest;
static constexpr const char *kChannelRpcRes = ioui::ReservedChannels::RpcResponse;

// 标准 message 面名称. legacy raw channel 保留兼容, C#/业务层应优先使用这些名字.
static constexpr const char *kMessageFrameIn = "netio.frame.in";
static constexpr const char *kMessageFrameOut = "netio.frame.out";
static constexpr const char *kMessageFrameSendTo = "netio.frame.sendto";
static constexpr const char *kMessageSelfUpdate = "netio.self.update";

static std::string NetFrameIdToString(const nlohmann::json &frame)
{
	if (!frame.is_object() || !frame.contains("id"))
		return std::string();
	const auto &id = frame["id"];
	try
	{
		if (id.is_string())
			return id.get<std::string>();
		if (id.is_number_unsigned())
			return std::to_string(id.get<uint64_t>());
		if (id.is_number_integer())
			return std::to_string(id.get<int64_t>());
	}
	catch (...)
	{
	}
	return std::string();
}

// 维护设备上下文，deviceIndex -> Context
std::map<int, DeviceContext> deviceContexts;

// 毫秒时间戳
static inline int64_t NowMs()
{
	using namespace std::chrono;
	return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

// peer 注册/注销/触达
static void PeerAdd(DeviceContext &ctx, const std::string &sid, const std::string &protocol,
					const std::string &addr, const std::string &role)
{
	std::lock_guard<std::mutex> lk(ctx.peersMutex);
	auto &p = ctx.peers[sid];
	p.sid = sid;
	p.protocol = protocol;
	p.addr = addr;
	p.role = role;
	if (p.sinceMs == 0)
		p.sinceMs = NowMs();
	p.lastSeenMs = p.sinceMs;
}
static void PeerRemove(DeviceContext &ctx, const std::string &sid)
{
	std::lock_guard<std::mutex> lk(ctx.peersMutex);
	ctx.peers.erase(sid);
}
static void PeerTouch(DeviceContext &ctx, const std::string &sid)
{
	std::lock_guard<std::mutex> lk(ctx.peersMutex);
	auto it = ctx.peers.find(sid);
	if (it != ctx.peers.end())
		it->second.lastSeenMs = NowMs();
}

// 序列化单个 peer (调用方需持锁或确保 p 可安全读取)
static nlohmann::json PeerToJson(const DeviceContext::PeerInfo &p)
{
	nlohmann::json j;
	j["sid"] = p.sid;
	j["protocol"] = p.protocol;
	j["addr"] = p.addr;
	j["role"] = p.role;
	j["name"] = p.name;
	j["tags"] = p.tags;
	j["sinceMs"] = p.sinceMs;
	j["lastSeenMs"] = p.lastSeenMs;
	return j;
}

static void PushPluginChannel(uint8 devIdx, DeviceContext &ctx, const char *channelName, const std::string &payload)
{
	ctx.channelBinding.DispatchText(devIdx, channelName, payload);
}

static nlohmann::json BuildPeersJson(DeviceContext &ctx)
{
	nlohmann::json arr = nlohmann::json::array();
	std::lock_guard<std::mutex> lk(ctx.peersMutex);
	for (const auto &kv : ctx.peers)
		arr.push_back(PeerToJson(kv.second));
	return arr;
}

static std::string BuildCapabilitiesJson(const DeviceContext &ctx)
{
	nlohmann::json caps;
	caps["plugin"] = "NETIO";
	caps["version"] = 1;
	caps["rpc"] = true;
	caps["message"] = true;
	caps["protocol"] = ctx.protocol;
	caps["channels"] = nlohmann::json::array({{{"name", kMessageFrameIn}, {"direction", "plugin_to_host"}, {"contentType", "application/json"}, {"mode", "message"}},
											  {{"name", kMessageFrameOut}, {"direction", "host_to_plugin"}, {"contentType", "application/json"}, {"mode", "message"}},
											  {{"name", kMessageFrameSendTo}, {"direction", "host_to_plugin"}, {"contentType", "application/json"}, {"mode", "message"}},
											  {{"name", kMessageSelfUpdate}, {"direction", "host_to_plugin"}, {"contentType", "application/json"}, {"mode", "message"}},
											  {{"name", kChannelIn}, {"direction", "plugin_to_host"}, {"contentType", "application/json"}, {"mode", "stream"}},
											  {{"name", kChannelOut}, {"direction", "host_to_plugin"}, {"contentType", "application/json"}, {"mode", "stream"}},
											  {{"name", kChannelPeers}, {"direction", "bidirectional"}, {"contentType", "application/json"}, {"mode", "request"}},
											  {{"name", kChannelSelf}, {"direction", "host_to_plugin"}, {"contentType", "application/json"}, {"mode", "command"}},
											  {{"name", kChannelHub}, {"direction", "host_to_plugin"}, {"contentType", "application/json"}, {"mode", "command"}},
											  {{"name", kChannelSendTo}, {"direction", "host_to_plugin"}, {"contentType", "text/plain+json"}, {"mode", "command"}},
											  {{"name", kChannelEvent}, {"direction", "plugin_to_host"}, {"contentType", "application/json"}, {"mode", "event"}},
											  {{"name", kChannelCapabilities}, {"direction", "bidirectional"}, {"contentType", "application/json"}, {"mode", "request"}},
											  {{"name", kChannelRpcReq}, {"direction", "host_to_plugin"}, {"contentType", "application/json"}, {"mode", "request"}},
											  {{"name", kChannelRpcRes}, {"direction", "plugin_to_host"}, {"contentType", "application/json"}, {"mode", "response"}}});
	return caps.dump();
}

static void PushRpcResponse(uint8 devIdx, DeviceContext &ctx, const std::string &requestId, bool ok, const nlohmann::json &payload, const std::string &errorMessage = std::string())
{
	ctx.channelBinding.DispatchRpcResponseJson(
		devIdx,
		requestId,
		ok,
		ok ? payload.dump() : std::string(),
		ok ? std::string() : "rpc_error",
		errorMessage);
}

static bool TryExtractPluginMessagePayload(const BYTE *data, unsigned int size, nlohmann::json &outPayload)
{
	if (!data || size == 0)
	{
		outPayload = nlohmann::json();
		return true;
	}

	try
	{
		std::string body = ioui::BytesToString(data, size);
		auto json = nlohmann::json::parse(body);
		if (json.is_object() && json.contains("payload"))
			outPayload = json["payload"];
		else
			outPayload = json;
		return true;
	}
	catch (...)
	{
		outPayload = ioui::BytesToString(data, size);
		return true;
	}
}

static std::string PayloadToFrameText(const nlohmann::json &payload)
{
	if (payload.is_string())
		return payload.get<std::string>();
	if (payload.is_null())
		return std::string();
	return payload.dump();
}

// 向宿主推送 _event 保留通道事件 (peer_join / peer_leave / hello).
// 调用前请确保未持 peersMutex.
static void PushEvent(uint8 devIdx, DeviceContext &ctx, const std::string &evtName, const nlohmann::json &detail)
{
	ctx.channelBinding.DispatchEventJson(devIdx, evtName, detail.dump());
}

// 构造自身 _hello NetFrame, 供新连上时发送给对端.
static std::string BuildHelloFrame(const DeviceContext &ctx)
{
	nlohmann::json j;
	j["type"] = "evt";
	j["name"] = "_hello";
	nlohmann::json d;
	d["name"] = ctx.selfName;
	d["role"] = ctx.selfRole;
	d["tags"] = ctx.selfTags;
	j["data"] = d;
	return j.dump();
}

// PeerAdd + 推 peer_join 事件 (合并, 避免调用点重复).
static void PeerAddAndNotify(uint8 devIdx, DeviceContext &ctx,
							 const std::string &sid, const std::string &protocol,
							 const std::string &addr, const std::string &role)
{
	PeerAdd(ctx, sid, protocol, addr, role);
	nlohmann::json detail;
	{
		std::lock_guard<std::mutex> lk(ctx.peersMutex);
		auto it = ctx.peers.find(sid);
		if (it != ctx.peers.end())
			detail = PeerToJson(it->second);
	}
	if (!detail.is_null())
		PushEvent(devIdx, ctx, "peer_join", detail);
}

static void PeerRemoveAndNotify(uint8 devIdx, DeviceContext &ctx, const std::string &sid)
{
	nlohmann::json detail;
	{
		std::lock_guard<std::mutex> lk(ctx.peersMutex);
		auto it = ctx.peers.find(sid);
		if (it != ctx.peers.end())
			detail = PeerToJson(it->second);
		ctx.peers.erase(sid);
	}
	if (!detail.is_null())
		PushEvent(devIdx, ctx, "peer_leave", detail);
}

// 是否是 DI/AD 通道事件 (SetDI/SetAD/SetAll/ZeroDI/ZeroAD/ZeroAll).
static bool IsChannelEvt(const std::string &evt)
{
	return evt == "SetDI" || evt == "SetAD" || evt == "SetAll" || evt == "ZeroDI" || evt == "ZeroAD" || evt == "ZeroAll";
}

// ─── 协议统一 v2: io.* ↔ legacy Event 映射 ───
// 详见 IOUI/Config/NETIO/NETIO_协议统一实施文档.md §六.
static const char *IoNameToLegacyEvt(const std::string &name)
{
	if (name == "io.set_di")
		return "SetDI";
	if (name == "io.set_ad")
		return "SetAD";
	if (name == "io.set_all")
		return "SetAll";
	if (name == "io.zero_di")
		return "ZeroDI";
	if (name == "io.zero_ad")
		return "ZeroAD";
	if (name == "io.zero_all")
		return "ZeroAll";
	return nullptr;
}
static const char *LegacyEvtToIoName(const std::string &evt)
{
	if (evt == "SetDI")
		return "io.set_di";
	if (evt == "SetAD")
		return "io.set_ad";
	if (evt == "SetAll")
		return "io.set_all";
	if (evt == "ZeroDI")
		return "io.zero_di";
	if (evt == "ZeroAD")
		return "io.zero_ad";
	if (evt == "ZeroAll")
		return "io.zero_all";
	return nullptr;
}

// 把内部 Event 序列化为新协议 NetFrame (io.* 命名空间).
//   {"type":"evt","name":"io.set_di","data":{"channels":{"12":1,...},"message":"..."}}
static std::string BuildIoFrame(const Event &ev)
{
	const char *ioName = LegacyEvtToIoName(ev.evt);
	if (!ioName)
		return {};
	nlohmann::json j;
	j["type"] = "evt";
	j["name"] = ioName;
	nlohmann::json channels = nlohmann::json::object();
	for (auto &kv : ev.data)
	{
		try
		{
			channels[kv.first] = std::stoi(kv.second);
		}
		catch (...)
		{
			channels[kv.first] = kv.second;
		}
	}
	nlohmann::json d = nlohmann::json::object();
	d["channels"] = channels;
	if (!ev.msg.empty())
		d["message"] = ev.msg;
	j["data"] = d;
	return j.dump();
}

// 把新协议 io.* NetFrame 解析回内部 Event 模型.
// 返回 true 表示 j 是一个合法 io.* 控制帧 (ev 已填充), 否则 j 不是 io.* 帧.
static bool TryIoFrameToEvent(const nlohmann::json &j, Event &out)
{
	if (!j.is_object())
		return false;
	auto t = j.value("type", std::string());
	if (t != "evt")
		return false;
	auto name = j.value("name", std::string());
	const char *legacy = IoNameToLegacyEvt(name);
	if (!legacy)
		return false;
	out = Event();
	out.evt = legacy;
	if (j.contains("data") && j["data"].is_object())
	{
		const auto &d = j["data"];
		if (d.contains("message") && d["message"].is_string())
			out.msg = d["message"].get<std::string>();
		if (d.contains("channels") && d["channels"].is_object())
		{
			for (auto it2 = d["channels"].begin(); it2 != d["channels"].end(); ++it2)
			{
				std::string vs;
				const auto &v = it2.value();
				if (v.is_number_integer())
					vs = std::to_string(v.get<long long>());
				else if (v.is_number_float())
					vs = std::to_string((long long)v.get<double>());
				else if (v.is_string())
					vs = v.get<std::string>();
				else if (v.is_boolean())
					vs = v.get<bool>() ? "1" : "0";
				if (!vs.empty())
					out.data[it2.key()] = vs;
			}
		}
	}
	return true;
}

// 解析逗号/分号分隔字符串为去空白字符串列表.
static std::vector<std::string> ParseCsvList(const std::string &s)
{
	std::vector<std::string> out;
	std::string cur;
	auto flush = [&]()
	{
		size_t b = cur.find_first_not_of(" \t\r\n");
		size_t e = cur.find_last_not_of(" \t\r\n");
		if (b != std::string::npos)
			out.push_back(cur.substr(b, e - b + 1));
		cur.clear();
	};
	for (char c : s)
	{
		if (c == ',' || c == ';')
			flush();
		else
			cur.push_back(c);
	}
	flush();
	return out;
}

// 依据节点策略判定一个入站 IO 控制帧是否允许执行.
//   isNewProtocol=true  → 用 allowIoControl 网关
//   isNewProtocol=false → 用 allowLegacyIoEvent 网关 (兼容期默认开启)
// scope / allowlists 对两种协议一致生效.
// 备注: sid 为空 (历史上 NetIO::setRawInboundCallback 早于 peer 注册调用等特殊情形) 时,
//       走保守策略 — 仅在 scope=any 且无 IP/Name/Tag 白名单时放行.
static bool IsIoControlAllowed(DeviceContext &ctx, const std::string &sid, bool isNewProtocol)
{
	if (isNewProtocol ? !ctx.allowIoControl : !ctx.allowLegacyIoEvent)
		return false;

	std::string role, addr, name;
	std::vector<std::string> tags;
	{
		std::lock_guard<std::mutex> lk(ctx.peersMutex);
		auto it = ctx.peers.find(sid);
		if (it != ctx.peers.end())
		{
			role = it->second.role;
			addr = it->second.addr;
			name = it->second.name;
			tags = it->second.tags;
		}
	}

	// scope 检查
	if (ctx.ioControlSourceScope == "inbound")
	{
		if (role != "inbound")
			return false;
	}
	else if (ctx.ioControlSourceScope == "outbound")
	{
		if (role != "outbound")
			return false;
	}

	auto inList = [](const std::vector<std::string> &L, const std::string &v)
	{
		if (L.empty())
			return true;
		return std::find(L.begin(), L.end(), v) != L.end();
	};

	// addr = "ip:port" → 提取 ip
	std::string ip;
	{
		auto p = addr.find_last_of(':');
		ip = (p == std::string::npos) ? addr : addr.substr(0, p);
	}
	if (!inList(ctx.ioAllowIps, ip))
		return false;
	if (!inList(ctx.ioAllowNames, name))
		return false;

	if (!ctx.ioAllowTags.empty())
	{
		bool any = false;
		for (auto &tg : tags)
		{
			if (std::find(ctx.ioAllowTags.begin(), ctx.ioAllowTags.end(), tg) != ctx.ioAllowTags.end())
			{
				any = true;
				break;
			}
		}
		if (!any)
			return false;
	}
	return true;
}

// ws/tcp/udp 入站统一处理:
//   1. NetFrame 形 {"type":"evt","name":"_hello",...}: 更新 peer.name/tags, 推 peer_join 更新
//   2. 若 JSON 含 "evt" 字段且为 DI/AD 通道事件名, 进 pendingInbound 队列, 供 GetDeviceDI/AD 消费
//   3. 其余 NetFrame 透传到 "in" 通道; 若是 inbound session (sid 非空) 则在 JSON 顶层注入
//      "_src":"<sid>" 字段, 供宿主为 req 的 ack 定向回发到发送方 (而非广播).
static void HandleInboundText(uint8 devIdx, const std::string &text, const std::string &sid = std::string())
{
	auto it = deviceContexts.find(devIdx);
	if (it == deviceContexts.end())
		return;
	auto &ctx = it->second;

	bool consumedAsChannelEvt = false;
	// 注入 _src 后的最终透传文本 (为空时使用原始 text)
	std::string rewritten;
	try
	{
		auto j = nlohmann::json::parse(text);
		// _hello NetFrame
		if (j.is_object() && j.value("type", std::string()) == "evt" &&
			j.value("name", std::string()) == "_hello" && !sid.empty())
		{
			std::string peerName;
			std::vector<std::string> peerTags;
			std::string peerRole;
			if (j.contains("data") && j["data"].is_object())
			{
				auto &d = j["data"];
				if (d.contains("name") && d["name"].is_string())
					peerName = d["name"].get<std::string>();
				if (d.contains("role") && d["role"].is_string())
					peerRole = d["role"].get<std::string>();
				if (d.contains("tags") && d["tags"].is_array())
				{
					for (auto &t : d["tags"])
						if (t.is_string())
							peerTags.push_back(t.get<std::string>());
				}
			}
			nlohmann::json detail;
			{
				std::lock_guard<std::mutex> lk(ctx.peersMutex);
				auto pit = ctx.peers.find(sid);
				if (pit != ctx.peers.end())
				{
					pit->second.name = peerName;
					pit->second.tags = peerTags;
					detail = PeerToJson(pit->second);
				}
			}
			if (!detail.is_null())
				PushEvent(devIdx, ctx, "peer_update", detail);
			return;
		}
		if (j.is_object() && j.contains("evt") && j["evt"].is_string())
		{
			std::string evtName = j["evt"].get<std::string>();
			if (IsChannelEvt(evtName))
			{
				// 网关: allowLegacyIoEvent=0 时静默丢弃 (不触达 DI/AD 应用层, 也不透传给 "in")
				if (IsIoControlAllowed(ctx, sid, false))
				{
					Event e = Event::fromJson(j);
					std::lock_guard<std::mutex> lg(ctx.pendingInboundMutex);
					ctx.pendingInbound.push_back(std::move(e));
				}
				consumedAsChannelEvt = true;
			}
		}
		// 新协议 io.* 控制帧: {"type":"evt","name":"io.set_di|io.set_ad|...","data":{"channels":{...}}}
		// 通过 TryIoFrameToEvent 转为内部 Event 模型, 与旧协议共用 pendingInbound → GetDeviceDI/AD 管线.
		if (!consumedAsChannelEvt && j.is_object())
		{
			Event ioEv;
			if (TryIoFrameToEvent(j, ioEv))
			{
				if (IsIoControlAllowed(ctx, sid, true))
				{
					std::lock_guard<std::mutex> lg(ctx.pendingInboundMutex);
					ctx.pendingInbound.push_back(std::move(ioEv));
				}
				consumedAsChannelEvt = true;
			}
		}
		// 对 NetFrame (type=evt/req/ack) 注入 _src (inbound session 才有 sid);
		// req 分支的下游 C# 需要用它把 ack 定向 _sendto 回发送方.
		if (!consumedAsChannelEvt && !sid.empty() && j.is_object() &&
			j.contains("type") && j["type"].is_string())
		{
			j["_src"] = sid;
			rewritten = j.dump();
		}

		// 插件 → 宿主 RPC 转发: NetFrame req 包装为 _rpc.req envelope.
		// 宿主侧 IODevice::SubscribeChannelRequest(name) 按 envelope.topic 分发到对应 handler.
		if (j.is_object() && j.value("type", std::string()) == "req" && !sid.empty())
		{
			std::string origId = NetFrameIdToString(j);
			std::string topic = j.value("name", std::string());
			if (!origId.empty() && !topic.empty())
			{
				const std::string requestId = std::string("p:") + origId;
				bool rejected = false;
				{
					std::lock_guard<std::mutex> lk(ctx.pendingPeerRequestsMutex);
					if (ctx.pendingPeerRequests.size() >= DeviceContext::kMaxPendingPeerRequests)
					{
						rejected = true;
					}
					else
					{
						DeviceContext::PendingPeerRequest pr;
						pr.srcSid = sid;
						pr.originalId = origId;
						pr.topic = topic;
						pr.deadlineMs = NowMs() + DeviceContext::kPendingPeerRequestTtlMs;
						ctx.pendingPeerRequests[requestId] = std::move(pr);
					}
				}
				if (rejected)
				{
					// 主蝮已达到 RPC 并发上限, 直接回 NetFrame ack {ok:false, errorMessage:"host busy"}.
					nlohmann::json ack;
					ack["type"] = "ack";
					ack["id"] = origId;
					ack["name"] = topic;
					ack["ok"] = false;
					ack["data"] = nlohmann::json::object();
					ack["errorMessage"] = "host busy: pending peer request limit reached";
					std::string legacy = std::string("sid:") + sid + "\n" + ack.dump();
					WritePluginChannel(devIdx, kChannelSendTo,
									   reinterpret_cast<const BYTE *>(legacy.data()),
									   static_cast<unsigned int>(legacy.size()));
					return;
				}
				nlohmann::json env;
				env["requestId"] = requestId;
				env["topic"] = topic;
				env["contentType"] = "application/json";
				if (j.contains("data"))
					env["payload"] = j["data"];
				else
					env["payload"] = nlohmann::json::object();
				nlohmann::json meta;
				meta["srcSid"] = sid;
				env["metadata"] = meta;
				ctx.channelBinding.DispatchText(devIdx, kChannelRpcReq, env.dump());
			}
		}
	}
	catch (...)
	{ /* 非 JSON, 原样透传 */
	}

	if (consumedAsChannelEvt)
		return;

	const std::string &out = rewritten.empty() ? text : rewritten;
	ctx.channelBinding.DispatchText(devIdx, kChannelIn, out);
	ctx.channelBinding.DispatchMessageJson(devIdx, kMessageFrameIn, out);
}

std::shared_ptr<mINI::INIFile> g_iniFile = nullptr;
std::shared_ptr<mINI::INIStructure> g_iniStructure = nullptr;

const BYTE maxInputCount = 240;
const BYTE funcChannel = 240;
const BYTE portChannel = funcChannel + 5; // 245
// 246 自定义发送标识  247 channel 值   248 value值

// 解析 "host:port,host:port" → 列表, 忽略空白与空串.
static std::vector<std::pair<std::string, uint16_t>> ParseRemotes(const std::string &s)
{
	std::vector<std::pair<std::string, uint16_t>> out;
	std::string cur;
	auto flush = [&]()
	{
		std::string t = cur;
		cur.clear();
		// trim
		size_t b = t.find_first_not_of(" \t\r\n");
		size_t e = t.find_last_not_of(" \t\r\n");
		if (b == std::string::npos)
			return;
		t = t.substr(b, e - b + 1);
		auto colon = t.find_last_of(':');
		if (colon == std::string::npos || colon == 0)
			return;
		std::string host = t.substr(0, colon);
		try
		{
			int port = std::stoi(t.substr(colon + 1));
			if (port > 0 && port < 65536)
				out.emplace_back(host, (uint16_t)port);
		}
		catch (...)
		{
		}
	};
	for (char c : s)
	{
		if (c == ',' || c == ';')
			flush();
		else
			cur.push_back(c);
	}
	flush();
	return out;
}

// 为 ws 协议新增一个出站 client (懒连接+自动重连), 注册到 peers 并发 _hello.
static void SpawnOutboundWs(uint8 devIdx, DeviceContext &ctx, const std::string &host, uint16_t port)
{
	std::string addr = host + ":" + std::to_string(port);
	if (ctx.outboundWs.count(addr))
		return;
	auto cli = std::make_shared<netio_servers::BeastWsClient>(ctx.ioRunner->io(), host, port);
	std::string sid = "out:" + addr;
	cli->SetOnMessage([devIdx, sid](const std::string &text)
					  {
		auto itx = deviceContexts.find(devIdx);
		if (itx != deviceContexts.end()) PeerTouch(itx->second, sid);
		HandleInboundText(devIdx, text, sid); });
	cli->SetOnConnect([devIdx, sid, addr]()
					  {
		auto itx = deviceContexts.find(devIdx);
		if (itx == deviceContexts.end()) return;
		PeerAddAndNotify(devIdx, itx->second, sid, "ws", addr, "outbound");
		auto cit = itx->second.outboundWs.find(addr);
		if (cit != itx->second.outboundWs.end()) cit->second->Send(BuildHelloFrame(itx->second)); });
	cli->SetOnDisconnect([devIdx, sid]()
						 {
		auto itx = deviceContexts.find(devIdx);
		if (itx != deviceContexts.end()) PeerRemoveAndNotify(devIdx, itx->second, sid); });
	ctx.outboundWs[addr] = cli;
	cli->Start();
}

static void SpawnOutboundTcp(uint8 devIdx, DeviceContext &ctx, const std::string &host, uint16_t port)
{
	std::string addr = host + ":" + std::to_string(port);
	if (ctx.outboundTcp.count(addr))
		return;
	auto cli = std::make_shared<netio_servers::AsioTcpClient>(ctx.ioRunner->io(), host, port);
	std::string sid = "out:" + addr;
	cli->SetOnMessage([devIdx, sid](const std::string &text)
					  {
		auto itx = deviceContexts.find(devIdx);
		if (itx != deviceContexts.end()) PeerTouch(itx->second, sid);
		HandleInboundText(devIdx, text, sid); });
	cli->SetOnConnect([devIdx, sid, addr]()
					  {
		auto itx = deviceContexts.find(devIdx);
		if (itx == deviceContexts.end()) return;
		PeerAddAndNotify(devIdx, itx->second, sid, "tcp", addr, "outbound");
		auto cit = itx->second.outboundTcp.find(addr);
		if (cit != itx->second.outboundTcp.end()) cit->second->Send(BuildHelloFrame(itx->second)); });
	cli->SetOnDisconnect([devIdx, sid]()
						 {
		auto itx = deviceContexts.find(devIdx);
		if (itx != deviceContexts.end()) PeerRemoveAndNotify(devIdx, itx->second, sid); });
	ctx.outboundTcp[addr] = cli;
	cli->Start();
}

// OpenDevice函数，读取配置并初始化设备上下文
IOUI_API int IOUI_CALL OpenDevice(uint8 deviceIndex)
{
	int _port = 20000 + deviceIndex;

	std::string config_file_path = dh::Paths::Instance().GetConfigDir() + "NETIO/config.ini";

	if (!g_iniFile)
		g_iniFile = std::make_shared<mINI::INIFile>(config_file_path);
	if (!g_iniStructure)
		g_iniStructure = std::make_shared<mINI::INIStructure>();
	g_iniFile->read(*g_iniStructure);
	auto &ini = *g_iniStructure;

	auto deviceSectionName = BuildDeviceAttribute("device", deviceIndex);
	auto &defaultSection = ini["default"];
	std::map<std::string, std::string> mergedConfig;

	for (const auto &kv : defaultSection)
		mergedConfig[kv.first] = kv.second;
	auto &deviceSectionMap = ini[deviceSectionName];
	for (const auto &kv : deviceSectionMap)
		mergedConfig[kv.first] = kv.second;

	// 获取或创建设备上下文
	auto &ctx = deviceContexts[deviceIndex];

	if (ctx.lastDOStatus.empty())
	{
		ctx.lastDOStatus.resize(devInfo.InputCount, 0);
	}
	ctx.event = Event();

	// 协议选择 (默认 udp 以兼容老配置)
	ctx.protocol = "udp";
	if (mergedConfig.count("protocol"))
	{
		std::string p = mergedConfig["protocol"];
		std::transform(p.begin(), p.end(), p.begin(), ::tolower);
		if (p == "udp" || p == "tcp" || p == "ws")
			ctx.protocol = p;
	}

	// ─── 协议统一 v2: IO 控制面网关 & 出站方言 (三协议通用) ───
	if (mergedConfig.count("io_outbound_dialect"))
	{
		std::string d = mergedConfig["io_outbound_dialect"];
		std::transform(d.begin(), d.end(), d.begin(), ::tolower);
		if (d == "legacy" || d == "frame" || d == "auto")
			ctx.ioOutboundDialect = d;
	}
	auto parseBoolCfg = [&](const std::string &key, bool &out)
	{
		if (!mergedConfig.count(key))
			return;
		std::string v = mergedConfig[key];
		std::transform(v.begin(), v.end(), v.begin(), ::tolower);
		out = (v == "1" || v == "true" || v == "yes" || v == "on");
	};
	parseBoolCfg("allow_io_control", ctx.allowIoControl);
	parseBoolCfg("allow_legacy_io_event", ctx.allowLegacyIoEvent);
	if (mergedConfig.count("io_control_source_scope"))
	{
		std::string s = mergedConfig["io_control_source_scope"];
		std::transform(s.begin(), s.end(), s.begin(), ::tolower);
		if (s == "any" || s == "inbound" || s == "outbound")
			ctx.ioControlSourceScope = s;
	}
	if (mergedConfig.count("io_control_allow_ips"))
		ctx.ioAllowIps = ParseCsvList(mergedConfig["io_control_allow_ips"]);
	if (mergedConfig.count("io_control_allow_names"))
		ctx.ioAllowNames = ParseCsvList(mergedConfig["io_control_allow_names"]);
	if (mergedConfig.count("io_control_allow_tags"))
		ctx.ioAllowTags = ParseCsvList(mergedConfig["io_control_allow_tags"]);

	if (ctx.protocol == "udp")
	{
		// —— UDP 模式: 与 ws/tcp 共用 HandleInboundText 管线 —— //
		ctx.heartbeatIntervalSeconds = 5;
		if (mergedConfig.count("heartbeat_interval"))
			ctx.heartbeatIntervalSeconds = std::stoi(mergedConfig["heartbeat_interval"]);

		// 统一: 出站目的地只来自 remotes=h:p,h:p,...
		if (mergedConfig.count("remotes"))
		{
			for (auto &hp : ParseRemotes(mergedConfig["remotes"]))
			{
				bool dup = false;
				for (auto &e : ctx.remotes)
					if (e.first == hp.first && e.second == hp.second)
					{
						dup = true;
						break;
					}
				if (!dup)
					ctx.remotes.emplace_back(hp.first, hp.second);
			}
		}

		auto netIOPtr = std::make_shared<NetIO>(std::to_string(_port));
		if (!netIOPtr->isServiceCreated())
		{
			deviceContexts.erase(deviceIndex);
			return 0;
		}
		ctx.netIO = netIOPtr;
		netIOPtr->setEventLimit("SetAxis", 60);

		// 把每一帧 UDP 入站文本交给统一入口, 与 ws/tcp 行为一致.
		// udp peer 以源地址作为 sid key ("udp:ip:port"), 首次出现 PeerAddAndNotify, 之后 PeerTouch.
		uint8 devIdx = deviceIndex;
		netIOPtr->setRawInboundCallback(
			[devIdx](const std::string &text, const std::string &fromIp, int fromPort)
			{
				auto itx = deviceContexts.find(devIdx);
				if (itx == deviceContexts.end())
					return;
				auto &c = itx->second;
				std::string addr = fromIp + ":" + std::to_string(fromPort);
				std::string sid = "udp:" + addr;
				bool isNew;
				{
					std::lock_guard<std::mutex> lk(c.peersMutex);
					isNew = (c.peers.find(sid) == c.peers.end());
				}
				if (isNew)
					PeerAddAndNotify(devIdx, c, sid, "udp", addr, "inbound");
				else
					PeerTouch(c, sid);
				HandleInboundText(devIdx, text, sid);
			});

		netIOPtr->start();
		return 1;
	}

	// —— WS / TCP 帧模式 —— //
	ctx.ioRunner = std::make_unique<netio_servers::IoRunner>();

	if (ctx.protocol == "ws")
	{
		ctx.listen_port = 9600;
		if (mergedConfig.count("port"))
			ctx.listen_port = std::stoi(mergedConfig["port"]);
		if (mergedConfig.count("ws_path"))
			ctx.ws_path = mergedConfig["ws_path"];
		if (mergedConfig.count("self_name"))
			ctx.selfName = mergedConfig["self_name"];
		if (mergedConfig.count("peer_timeout_ms"))
			ctx.peerTimeoutMs = std::stoi(mergedConfig["peer_timeout_ms"]);

		ctx.wsServer = std::make_unique<netio_servers::BeastWsServer>(ctx.ioRunner->io());
		uint8 devIdx = deviceIndex;
		ctx.wsServer->SetOnMessage(
			[devIdx](const std::string &sid, const std::string &text)
			{
				auto itx = deviceContexts.find(devIdx);
				if (itx != deviceContexts.end())
					PeerTouch(itx->second, sid);
				HandleInboundText(devIdx, text, sid);
			});
		ctx.wsServer->SetOnOpen(
			[devIdx](const std::string &sid, const std::string &addr)
			{
				auto itx = deviceContexts.find(devIdx);
				if (itx == deviceContexts.end())
					return;
				PeerAddAndNotify(devIdx, itx->second, sid, "ws", addr, "inbound");
				if (itx->second.wsServer)
					itx->second.wsServer->SendTo(sid, BuildHelloFrame(itx->second));
			});
		ctx.wsServer->SetOnClose(
			[devIdx](const std::string &sid)
			{
				auto itx = deviceContexts.find(devIdx);
				if (itx != deviceContexts.end())
					PeerRemoveAndNotify(devIdx, itx->second, sid);
			});
		if (!ctx.wsServer->Start((uint16_t)ctx.listen_port))
		{
			ctx.wsServer.reset();
			ctx.ioRunner.reset();
			deviceContexts.erase(deviceIndex);
			return 0;
		}
		// 出站 client: 仅通过 remotes=a:1,b:2 列表配置 (三协议统一).
		if (mergedConfig.count("remotes"))
		{
			for (auto &hp : ParseRemotes(mergedConfig["remotes"]))
			{
				ctx.remotes.emplace_back(hp.first, hp.second);
				SpawnOutboundWs(deviceIndex, ctx, hp.first, hp.second);
			}
		}
		return 1;
	}

	if (ctx.protocol == "tcp")
	{
		ctx.listen_port = 9700;
		if (mergedConfig.count("port"))
			ctx.listen_port = std::stoi(mergedConfig["port"]);
		if (mergedConfig.count("self_name"))
			ctx.selfName = mergedConfig["self_name"];
		if (mergedConfig.count("peer_timeout_ms"))
			ctx.peerTimeoutMs = std::stoi(mergedConfig["peer_timeout_ms"]);

		ctx.tcpServer = std::make_unique<netio_servers::AsioTcpServer>(ctx.ioRunner->io());
		uint8 devIdx = deviceIndex;
		ctx.tcpServer->SetOnMessage(
			[devIdx](const std::string &sid, const std::string &text)
			{
				auto itx = deviceContexts.find(devIdx);
				if (itx != deviceContexts.end())
					PeerTouch(itx->second, sid);
				HandleInboundText(devIdx, text, sid);
			});
		ctx.tcpServer->SetOnOpen(
			[devIdx](const std::string &sid, const std::string &addr)
			{
				auto itx = deviceContexts.find(devIdx);
				if (itx == deviceContexts.end())
					return;
				PeerAddAndNotify(devIdx, itx->second, sid, "tcp", addr, "inbound");
				if (itx->second.tcpServer)
					itx->second.tcpServer->SendTo(sid, BuildHelloFrame(itx->second));
			});
		ctx.tcpServer->SetOnClose(
			[devIdx](const std::string &sid)
			{
				auto itx = deviceContexts.find(devIdx);
				if (itx != deviceContexts.end())
					PeerRemoveAndNotify(devIdx, itx->second, sid);
			});
		if (!ctx.tcpServer->Start((uint16_t)ctx.listen_port))
		{
			ctx.tcpServer.reset();
			ctx.ioRunner.reset();
			deviceContexts.erase(deviceIndex);
			return 0;
		}
		if (mergedConfig.count("remotes"))
		{
			for (auto &hp : ParseRemotes(mergedConfig["remotes"]))
			{
				ctx.remotes.emplace_back(hp.first, hp.second);
				SpawnOutboundTcp(deviceIndex, ctx, hp.first, hp.second);
			}
		}
		return 1;
	}

	deviceContexts.erase(deviceIndex);
	return 0;
}

// CloseDevice函数，释放设备上下文资源
IOUI_API int IOUI_CALL CloseDevice(uint8 deviceIndex)
{
	auto it = deviceContexts.find(deviceIndex);
	if (it != deviceContexts.end())
	{
		// 1. 先请求服务器/客户端停止：关闭 acceptor，并把会话关闭任务 post 给 io 线程。
		//    此时 io 线程仍在运行，这些 post 才可能被执行。
		for (auto &kv : it->second.outboundWs)
			kv.second->Stop();
		for (auto &kv : it->second.outboundTcp)
			kv.second->Stop();
		if (it->second.wsServer)
			it->second.wsServer->Stop();
		if (it->second.tcpServer)
			it->second.tcpServer->Stop();

		// 2. 再 join io 线程与 UDP 线程。必须在销毁服务器与上下文之前完成：
		//    挂起的 handler 捕获了 this / sessions_ / mu_，以及本上下文内的 peersMutex 等，
		//    若 io 线程仍在跑就 reset()，它会锁到已销毁的互斥量 (FORTIFY -> SIGABRT)。
		if (it->second.ioRunner)
			it->second.ioRunner->Stop();
		if (it->second.netIO)
			it->second.netIO->stop();

		// 3. 线程已退出，此时销毁对象与上下文才安全（服务器持有 ioRunner 的 io_context 引用，
		//    故必须先 reset 服务器再 reset ioRunner）。
		it->second.outboundWs.clear();
		it->second.outboundTcp.clear();
		it->second.wsServer.reset();
		it->second.tcpServer.reset();
		it->second.ioRunner.reset();

		deviceContexts.erase(it);
	}

	return 1;
}

IOUI_API int IOUI_CALL SetDeviceDO(uint8 deviceIndex, short *InDOStatus)
{
	auto &ctx = deviceContexts[deviceIndex];
	// 未初始化 (既无 UDP 也无 ws/tcp server) 视为不支持
	if (ctx.protocol == "udp" && !ctx.netIO)
		return 1;
	if (ctx.protocol == "ws" && !ctx.wsServer)
		return 1;
	if (ctx.protocol == "tcp" && !ctx.tcpServer)
		return 1;

	static std::vector<int> changedChannel;
	changedChannel.clear();

	auto &lastDOStatus = ctx.lastDOStatus;

	for (int i = 0; i < devInfo.InputCount; i++)
	{
		if (i >= maxInputCount && i <= 248)
		{
			continue;
		}
		if (InDOStatus[i] != lastDOStatus[i])
		{
			changedChannel.push_back(i);
		}
	}

	std::copy(InDOStatus, InDOStatus + devInfo.InputCount, lastDOStatus.begin());

	const short funcID = InDOStatus[funcChannel]; // 0 SetAll  1 SetDI  2 SetAD  10 ZeroAll  11 ZeroDI  12 ZeroAD
	const short cusSet = InDOStatus[246];

	if (!(funcID > 0 || changedChannel.size() > 0 || cusSet > 0))
		return 1;

	Event _netEventArg;
	_netEventArg.evt = "SetAll";

	for (int i : changedChannel)
	{
		const auto key = std::to_string(i);
		_netEventArg.data[key] = std::to_string(InDOStatus[i]);
	}

	int _customFlag = InDOStatus[funcChannel + 6];
	int _customChannel = InDOStatus[funcChannel + 7];
	int _customValue = InDOStatus[funcChannel + 8];

	if (_customFlag >= 1)
	{
		_netEventArg.data[std::to_string(_customChannel)] = std::to_string(_customValue);
	}

	if (funcID == 0)
	{
		_netEventArg.evt = "SetAll";
		if (_netEventArg.data.size() <= 0)
			return 1;
	}
	else if (funcID == 1)
	{
		_netEventArg.evt = "SetDI";
		if (_netEventArg.data.size() <= 0)
			return 1;
	}
	else if (funcID == 2)
	{
		_netEventArg.evt = "SetAD";
		if (_netEventArg.data.size() <= 0)
			return 1;
	}
	else if (funcID == 10)
	{
		_netEventArg.evt = "ZeroAll";
	}
	else if (funcID == 11)
	{
		_netEventArg.evt = "ZeroDI";
	}
	else if (funcID == 12)
	{
		_netEventArg.evt = "ZeroAD";
	}

	// —— 根据出站方言构造实际要发送的文本列表 (legacy=1帧, frame=1帧, auto=2帧) —— //
	std::vector<std::string> outTexts;
	if (ctx.ioOutboundDialect == "legacy")
	{
		outTexts.push_back(_netEventArg.toJson().dump());
	}
	else if (ctx.ioOutboundDialect == "frame")
	{
		std::string nf = BuildIoFrame(_netEventArg);
		if (!nf.empty())
			outTexts.push_back(std::move(nf));
		else
			outTexts.push_back(_netEventArg.toJson().dump()); // 事件名未知时回退 legacy
	}
	else
	{ // auto: 先发 legacy, 再发 frame, 让新旧对端都能处理
		outTexts.push_back(_netEventArg.toJson().dump());
		std::string nf = BuildIoFrame(_netEventArg);
		if (!nf.empty())
			outTexts.push_back(std::move(nf));
	}

	// —— 按 protocol 路由发送 —— //
	if (ctx.protocol == "udp")
	{
		int _ip1 = InDOStatus[funcChannel + 1];
		int _ip2 = InDOStatus[funcChannel + 2];
		int _ip3 = InDOStatus[funcChannel + 3];
		int _ip4 = InDOStatus[funcChannel + 4];

		std::string _ip;
		int _port = InDOStatus[portChannel];
		if (_ip1 == 0 && _ip2 == 0 && _ip3 == 0 && _ip4 == 0)
		{
			// 无指定目标: 取 remotes 列表首条作为默认 (UDP SetDeviceDO 兼容旧行为).
			if (ctx.remotes.empty())
				return 0;
			_ip = ctx.remotes.front().first;
			if (_port == 0)
				_port = ctx.remotes.front().second;
		}
		else
		{
			_ip = std::to_string(_ip1) + "." + std::to_string(_ip2) + "." + std::to_string(_ip3) + "." + std::to_string(_ip4);
		}

		// legacy 路径使用 sendEvent (含 Event id 分配); frame/auto 的新帧用 sendRaw 直发 JSON.
		if (ctx.ioOutboundDialect == "legacy")
		{
			ctx.netIO->sendEvent(_netEventArg, _ip, std::to_string(_port));
		}
		else
		{
			if (ctx.ioOutboundDialect == "auto")
			{
				// 先发旧 (含 id 维护)
				ctx.netIO->sendEvent(_netEventArg, _ip, std::to_string(_port));
				std::string nf = BuildIoFrame(_netEventArg);
				if (!nf.empty())
					ctx.netIO->sendRaw(nf, _ip, std::to_string(_port));
			}
			else
			{ // frame
				std::string nf = BuildIoFrame(_netEventArg);
				if (!nf.empty())
					ctx.netIO->sendRaw(nf, _ip, std::to_string(_port));
				else
					ctx.netIO->sendEvent(_netEventArg, _ip, std::to_string(_port));
			}
		}
	}
	else if (ctx.protocol == "ws" || ctx.protocol == "tcp")
	{
		// 每帧 (legacy / frame) 依次走目标定位/广播逻辑.
		int _ip1 = InDOStatus[funcChannel + 1];
		int _ip2 = InDOStatus[funcChannel + 2];
		int _ip3 = InDOStatus[funcChannel + 3];
		int _ip4 = InDOStatus[funcChannel + 4];
		int _port = InDOStatus[portChannel];
		bool hasTarget = (_ip1 || _ip2 || _ip3 || _ip4) && _port > 0;

		auto sendOne = [&](const std::string &text)
		{
			if (hasTarget)
			{
				std::string addr =
					std::to_string(_ip1) + "." + std::to_string(_ip2) + "." +
					std::to_string(_ip3) + "." + std::to_string(_ip4) + ":" + std::to_string(_port);
				if (ctx.protocol == "ws")
				{
					auto cit = ctx.outboundWs.find(addr);
					if (cit != ctx.outboundWs.end())
					{
						cit->second->Send(text);
						return;
					}
				}
				else
				{
					auto cit = ctx.outboundTcp.find(addr);
					if (cit != ctx.outboundTcp.end())
					{
						cit->second->Send(text);
						return;
					}
				}
				std::string matchSid;
				{
					std::lock_guard<std::mutex> lk(ctx.peersMutex);
					for (auto &kv : ctx.peers)
						if (kv.second.addr == addr && kv.second.role == "inbound")
						{
							matchSid = kv.first;
							break;
						}
				}
				if (!matchSid.empty())
				{
					if (ctx.protocol == "ws")
						ctx.wsServer->SendTo(matchSid, text);
					else
						ctx.tcpServer->SendTo(matchSid, text);
					return;
				}
				if (ctx.protocol == "ws")
				{
					SpawnOutboundWs(deviceIndex, ctx, std::to_string(_ip1) + "." + std::to_string(_ip2) + "." + std::to_string(_ip3) + "." + std::to_string(_ip4), (uint16_t)_port);
					auto cit = ctx.outboundWs.find(addr);
					if (cit != ctx.outboundWs.end())
						cit->second->Send(text);
				}
				else
				{
					SpawnOutboundTcp(deviceIndex, ctx, std::to_string(_ip1) + "." + std::to_string(_ip2) + "." + std::to_string(_ip3) + "." + std::to_string(_ip4), (uint16_t)_port);
					auto cit = ctx.outboundTcp.find(addr);
					if (cit != ctx.outboundTcp.end())
						cit->second->Send(text);
				}
				return;
			}
			// 无目标: 广播
			if (ctx.protocol == "ws")
			{
				if (ctx.wsServer)
					ctx.wsServer->Broadcast(text);
				for (auto &kv : ctx.outboundWs)
					if (kv.second && kv.second->IsConnected())
						kv.second->Send(text);
			}
			else
			{
				if (ctx.tcpServer)
					ctx.tcpServer->Broadcast(text);
				for (auto &kv : ctx.outboundTcp)
					if (kv.second && kv.second->IsConnected())
						kv.second->Send(text);
			}
		};

		for (auto &t : outTexts)
			sendOne(t);
	}

	return 1;
}

IOUI_API int IOUI_CALL GetDeviceDO(uint8 deviceIndex, short *OutDOStatus)
{
	auto &ctx = deviceContexts[deviceIndex];
	auto &lastDOStatus = ctx.lastDOStatus;
	std::fill_n(lastDOStatus.begin() + 246, 3, 0);
	std::copy(lastDOStatus.begin(), lastDOStatus.end(), OutDOStatus);
	return 1;
}

IOUI_API int IOUI_CALL GetDeviceDI(uint8 deviceIndex, BYTE *OutDIStatus)
{
	auto &ctx = deviceContexts[deviceIndex];

	auto applyDIEvent = [&](const Event &ev)
	{
		for (const auto &[key, value] : ev.data)
		{
			try
			{
				const auto channel = std::stoi(key);
				const auto val = std::stoi(value);
				if (channel >= 0 && channel < devInfo.InputCount)
				{
					OutDIStatus[channel] = val > 0 ? 1 : 0;
				}
			}
			catch (...)
			{
			}
		}
	};

	// —— 统一从 pendingInbound 消费 (udp / ws / tcp 行为一致) —— //
	// udp 心跳仍由 NetIO 线程内部负责; 此处只处理 DI 事件.
	if (ctx.protocol == "udp" && ctx.netIO && ctx.heartbeatIntervalSeconds > 0)
	{
		ctx.netIO->checkAndBroadcastHeartbeat("Active Heartbeat", ctx.heartbeatIntervalSeconds);
	}

	// peer 超时清理 (所有协议, 默认只扫描 udp role=inbound, ws/tcp 由 server OnClose 处理).
	// 每秒至多一次.
	if (ctx.peerTimeoutMs > 0)
	{
		int64_t now = NowMs();
		if (now - ctx.lastPeerSweepMs >= 1000)
		{
			ctx.lastPeerSweepMs = now;
			std::vector<std::string> expiredSids;
			{
				std::lock_guard<std::mutex> lk(ctx.peersMutex);
				for (auto &kv : ctx.peers)
				{
					if (kv.second.protocol == "udp" &&
						now - kv.second.lastSeenMs > ctx.peerTimeoutMs)
						expiredSids.push_back(kv.first);
				}
			}
			for (auto &sid : expiredSids)
				PeerRemoveAndNotify(deviceIndex, ctx, sid);
		}
	}

	// pending peer RPC 超时清理: 业务 handler 崩溃/不响应时避免 map 无限增长.
	// 超时后主动以 ok=false 回对端 NetFrame ack, 与 RespondChannelRequest 入口使用同一路径.
	{
		int64_t now = NowMs();
		if (now - ctx.lastPendingPeerSweepMs >= 1000)
		{
			ctx.lastPendingPeerSweepMs = now;
			std::vector<DeviceContext::PendingPeerRequest> expired;
			{
				std::lock_guard<std::mutex> lk(ctx.pendingPeerRequestsMutex);
				for (auto it = ctx.pendingPeerRequests.begin(); it != ctx.pendingPeerRequests.end();)
				{
					if (it->second.deadlineMs > 0 && now >= it->second.deadlineMs)
					{
						expired.push_back(it->second);
						it = ctx.pendingPeerRequests.erase(it);
					}
					else
					{
						++it;
					}
				}
			}
			for (auto &pr : expired)
			{
				nlohmann::json ack;
				ack["type"] = "ack";
				ack["id"] = pr.originalId;
				ack["name"] = pr.topic;
				ack["ok"] = false;
				ack["data"] = nlohmann::json::object();
				ack["errorMessage"] = "host timeout: handler did not respond within ttl";
				std::string legacy = std::string("sid:") + pr.srcSid + "\n" + ack.dump();
				WritePluginChannel(deviceIndex, kChannelSendTo,
								   reinterpret_cast<const BYTE *>(legacy.data()),
								   static_cast<unsigned int>(legacy.size()));
			}
		}
	}

	std::deque<Event> drained, remaining;
	{
		std::lock_guard<std::mutex> lg(ctx.pendingInboundMutex);
		drained.swap(ctx.pendingInbound);
	}
	bool any = false;
	for (auto &ev : drained)
	{
		if (ev.evt == "ZeroDI" || ev.evt == "ZeroAll")
		{
			std::fill_n(OutDIStatus, devInfo.InputCount, 0);
			any = true;
			if (ev.evt == "ZeroAll")
				remaining.push_back(std::move(ev)); // AD 分支也要看到
		}
		else if (ev.evt == "SetDI" || ev.evt == "SetAll")
		{
			applyDIEvent(ev);
			any = true;
			if (ev.evt == "SetAll")
				remaining.push_back(std::move(ev));
		}
		else
		{
			// SetAD / ZeroAD / 其它 —— 交还给 AD 分支
			remaining.push_back(std::move(ev));
		}
	}
	if (!remaining.empty())
	{
		std::lock_guard<std::mutex> lg(ctx.pendingInboundMutex);
		for (auto it = remaining.rbegin(); it != remaining.rend(); ++it)
			ctx.pendingInbound.push_front(std::move(*it));
	}
	return any ? 1 : 0;
}

IOUI_API int IOUI_CALL GetDeviceAD(uint8 deviceIndex, short *OutADStatus)
{
	auto &ctx = deviceContexts[deviceIndex];

	auto applyADEvent = [&](const Event &ev)
	{
		for (const auto &[key, value] : ev.data)
		{
			try
			{
				const auto channel = std::stoi(key);
				const auto val = std::stoi(value);
				if (channel >= 0 && channel <= devInfo.InputCount)
				{
					OutADStatus[channel] = (short)val;
				}
			}
			catch (...)
			{
			}
		}
	};

	// —— 统一从 pendingInbound 消费 AD 事件 (udp / ws / tcp 行为一致) —— //
	// 与 GetDeviceDI 协同: DI 分支会把非 DI 事件回填队列, 因此这里仍能拿到 SetAD/ZeroAD/SetAll/ZeroAll.
	std::deque<Event> drained;
	{
		std::lock_guard<std::mutex> lg(ctx.pendingInboundMutex);
		drained.swap(ctx.pendingInbound);
	}
	bool any = false;
	for (auto &ev : drained)
	{
		if (ev.evt == "ZeroAD" || ev.evt == "ZeroAll")
		{
			std::fill_n(OutADStatus, devInfo.AxisCount, 0);
			any = true;
		}
		else if (ev.evt == "SetAD" || ev.evt == "SetAll")
		{
			applyADEvent(ev);
			any = true;
		}
		// 其余 (SetDI/ZeroDI) 已在 DI 分支处理完毕, 此处丢弃.
	}
	return any ? 1 : 0;
}

IOUI_API int IOUI_CALL RefreshStreamingData(uint8 deviceIndex, BYTE *Data, unsigned int Size)
{
	return 0;
}

// ─────────────────────────────────────────────────────────────
//  通用插件通道 (Socket.IO 化)
// ─────────────────────────────────────────────────────────────

// 宿主 → 插件 下行写入. 通道名固定为 "out"，根据当前 protocol 路由:
//  - ws  : WebSocket 文本帧广播给所有已连接对端
//  - tcp : NDJSON 行广播给所有已连接对端
//  - udp : 原文本 UDP 发送到 remote_ip:remote_port (不再按 Event 框架解析)
// 三种协议下接收端收到的 JSON 字节与宿主写入的一致.
IOUI_API int IOUI_CALL WritePluginChannel(uint8 deviceIndex, const char *channelName, const BYTE *data, unsigned int size)
{
	if (!channelName)
		return 0;
	auto it = deviceContexts.find(deviceIndex);
	if (it == deviceContexts.end())
		return 0;
	auto &ctx = it->second;

	if (std::strcmp(channelName, kMessageFrameOut) == 0)
	{
		nlohmann::json payload;
		if (!TryExtractPluginMessagePayload(data, size, payload))
			return 0;
		std::string text = PayloadToFrameText(payload);
		return WritePluginChannel(deviceIndex, kChannelOut, reinterpret_cast<const BYTE *>(text.data()), static_cast<unsigned int>(text.size()));
	}

	if (std::strcmp(channelName, kMessageFrameSendTo) == 0)
	{
		nlohmann::json payload;
		if (!TryExtractPluginMessagePayload(data, size, payload) || !payload.is_object())
			return 0;
		std::string target = payload.value("target", "");
		if (target.empty())
			target = payload.value("sid", "");
		if (!target.empty() && target.rfind("sid:", 0) != 0 && payload.contains("sid"))
			target = "sid:" + target;
		if (target.empty())
			return 0;
		nlohmann::json frame = payload.contains("frame") ? payload["frame"] : payload.value("payload", nlohmann::json());
		std::string text = PayloadToFrameText(frame);
		std::string legacy = target + "\n" + text;
		return WritePluginChannel(deviceIndex, kChannelSendTo, reinterpret_cast<const BYTE *>(legacy.data()), static_cast<unsigned int>(legacy.size()));
	}

	if (std::strcmp(channelName, kMessageSelfUpdate) == 0)
	{
		nlohmann::json payload;
		if (!TryExtractPluginMessagePayload(data, size, payload))
			return 0;
		std::string body = PayloadToFrameText(payload);
		return WritePluginChannel(deviceIndex, kChannelSelf, reinterpret_cast<const BYTE *>(body.data()), static_cast<unsigned int>(body.size()));
	}

	// 保留通道: "_peers" — 请求 peers 快照, 通过 channelDispatcher 以 JSON 文本回推给宿主
	if (std::strcmp(channelName, kChannelPeers) == 0)
	{
		PushPluginChannel(deviceIndex, ctx, kChannelPeers, BuildPeersJson(ctx).dump());
		return 1;
	}

	if (std::strcmp(channelName, kChannelCapabilities) == 0)
	{
		PushPluginChannel(deviceIndex, ctx, kChannelCapabilities, BuildCapabilitiesJson(ctx));
		return 1;
	}

	if (std::strcmp(channelName, kChannelRpcReq) == 0)
	{
		try
		{
			std::string body = ioui::BytesToString(data, size);
			auto req = nlohmann::json::parse(body);
			std::string requestId = req.value("requestId", "");
			std::string topic = req.value("topic", "");
			if (topic == "netio.capabilities" || topic == "plugin.capabilities")
			{
				PushRpcResponse(deviceIndex, ctx, requestId, true, nlohmann::json::parse(BuildCapabilitiesJson(ctx)));
				return 1;
			}
			if (topic == "netio.peers")
			{
				PushRpcResponse(deviceIndex, ctx, requestId, true, BuildPeersJson(ctx));
				return 1;
			}
			PushRpcResponse(deviceIndex, ctx, requestId, false, nlohmann::json(), "unsupported NETIO rpc topic");
		}
		catch (...)
		{
			return 0;
		}
		return 1;
	}

	// 宿主 → 插件 _rpc.res: 把 IODevice::RespondChannelRequest 的响应翻译为 NetFrame ack 回发原 peer.
	// requestId 必须以 "p:" 前缀 (NETIO 在 HandleInboundText 中给入站 req 注入的前缀).
	if (std::strcmp(channelName, kChannelRpcRes) == 0)
	{
		try
		{
			std::string body = ioui::BytesToString(data, size);
			auto res = nlohmann::json::parse(body);
			std::string requestId = res.value("requestId", "");
			if (requestId.rfind("p:", 0) != 0)
				return 0; // 非 plugin→host 路径, 忽略 (host→plugin 自身回复无需写入 ack)

			DeviceContext::PendingPeerRequest pending;
			bool found = false;
			{
				std::lock_guard<std::mutex> lk(ctx.pendingPeerRequestsMutex);
				auto it = ctx.pendingPeerRequests.find(requestId);
				if (it != ctx.pendingPeerRequests.end())
				{
					pending = it->second;
					ctx.pendingPeerRequests.erase(it);
					found = true;
				}
			}
			if (!found)
				return 0;

			nlohmann::json ack;
			ack["type"] = "ack";
			ack["id"] = pending.originalId;
			ack["name"] = pending.topic;
			ack["ok"] = res.value("ok", true);
			if (res.contains("payload"))
				ack["data"] = res["payload"];
			else
				ack["data"] = nlohmann::json::object();
			if (res.contains("errorMessage") && res["errorMessage"].is_string())
				ack["errorMessage"] = res["errorMessage"].get<std::string>();

			std::string ackText = ack.dump();
			std::string legacy = std::string("sid:") + pending.srcSid + "\n" + ackText;
			return WritePluginChannel(deviceIndex, kChannelSendTo,
									  reinterpret_cast<const BYTE *>(legacy.data()),
									  static_cast<unsigned int>(legacy.size()));
		}
		catch (...)
		{
			return 0;
		}
	}

	// 保留通道: "_self" — 设置自身 name/tags/role; payload = JSON {"name","tags","role"}
	if (std::strcmp(channelName, kChannelSelf) == 0)
	{
		try
		{
			std::string body = ioui::BytesToString(data, size);
			auto j = nlohmann::json::parse(body);
			if (j.is_object())
			{
				if (j.contains("name") && j["name"].is_string())
					ctx.selfName = j["name"].get<std::string>();
				if (j.contains("role") && j["role"].is_string())
					ctx.selfRole = j["role"].get<std::string>();
				if (j.contains("tags") && j["tags"].is_array())
				{
					ctx.selfTags.clear();
					for (auto &t : j["tags"])
						if (t.is_string())
							ctx.selfTags.push_back(t.get<std::string>());
				}
			}
			// 广播更新后的 _hello 给所有对端
			std::string hello = BuildHelloFrame(ctx);
			if (ctx.wsServer)
				ctx.wsServer->Broadcast(hello);
			if (ctx.tcpServer)
				ctx.tcpServer->Broadcast(hello);
			for (auto &kv : ctx.outboundWs)
				kv.second->Send(hello);
			for (auto &kv : ctx.outboundTcp)
				kv.second->Send(hello);
		}
		catch (...)
		{
			return 0;
		}
		return 1;
	}

	// 保留通道: "_hub" — 有界、带 TTL/幂等键的屏幕定向中继。
	if (std::strcmp(channelName, kChannelHub) == 0)
	{
		try
		{
			auto request = nlohmann::json::parse(ioui::BytesToString(data, size));
			std::string target = request.value("target", std::string());
			std::string payload = request.contains("payload") && request["payload"].is_string()
				? request["payload"].get<std::string>()
				: request.value("payload", nlohmann::json::object()).dump();
			int64_t ttlMs = request.value("ttlMs", 5000LL);
			std::string key = request.value("idempotencyKey", std::string());
			auto nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(
				std::chrono::system_clock::now().time_since_epoch()).count();
			if (!ctx.hubRelay.Enqueue(target, payload, nowMs, ttlMs, key)) return 0;
			auto ready = ctx.hubRelay.DrainReady(nowMs);
			for (const auto &message : ready)
			{
				std::string routed = message.target + "\n" + message.payload;
				if (WritePluginChannel(deviceIndex, kChannelSendTo,
					reinterpret_cast<const BYTE *>(routed.data()),
					static_cast<unsigned int>(routed.size())) == 0)
					return 0;
			}
			return 1;
		}
		catch (...) { return 0; }
	}
	// 保留通道: "_sendto" — 定向发送; payload 第一行 = "ip:port" 或 "sid:<sid>", 其后为 frame
	if (std::strcmp(channelName, kChannelSendTo) == 0)
	{
		std::string body = ioui::BytesToString(data, size);
		auto nl = body.find('\n');
		if (nl == std::string::npos)
			return 0;
		std::string target = body.substr(0, nl);
		std::string text = body.substr(nl + 1);
		if (!target.empty() && target.back() == '\r')
			target.pop_back();
		// 解析 target: 支持 "sid:<sid>" 或 "ip:port"
		std::string sidHint, addr;
		if (target.rfind("sid:", 0) == 0)
			sidHint = target.substr(4);
		else
			addr = target;

		if (ctx.protocol == "ws" || ctx.protocol == "tcp")
		{
			if (!addr.empty())
			{
				// 出站 client 优先
				if (ctx.protocol == "ws")
				{
					auto cit = ctx.outboundWs.find(addr);
					if (cit != ctx.outboundWs.end())
					{
						cit->second->Send(text);
						return 1;
					}
				}
				else
				{
					auto cit = ctx.outboundTcp.find(addr);
					if (cit != ctx.outboundTcp.end())
					{
						cit->second->Send(text);
						return 1;
					}
				}
				// inbound 匹配
				{
					std::lock_guard<std::mutex> lk(ctx.peersMutex);
					for (auto &kv : ctx.peers)
						if (kv.second.addr == addr && kv.second.role == "inbound")
						{
							sidHint = kv.first;
							break;
						}
				}
			}
			if (!sidHint.empty())
			{
				if (ctx.protocol == "ws" && ctx.wsServer)
					ctx.wsServer->SendTo(sidHint, text);
				if (ctx.protocol == "tcp" && ctx.tcpServer)
					ctx.tcpServer->SendTo(sidHint, text);
				return 1;
			}
			// 懒拨号
			if (!addr.empty())
			{
				auto colon = addr.find_last_of(':');
				if (colon != std::string::npos)
				{
					std::string host = addr.substr(0, colon);
					try
					{
						int p = std::stoi(addr.substr(colon + 1));
						if (p > 0 && p < 65536)
						{
							if (ctx.protocol == "ws")
							{
								SpawnOutboundWs(deviceIndex, ctx, host, (uint16_t)p);
								auto cit = ctx.outboundWs.find(addr);
								if (cit != ctx.outboundWs.end())
									cit->second->Send(text);
							}
							else
							{
								SpawnOutboundTcp(deviceIndex, ctx, host, (uint16_t)p);
								auto cit = ctx.outboundTcp.find(addr);
								if (cit != ctx.outboundTcp.end())
									cit->second->Send(text);
							}
							return 1;
						}
					}
					catch (...)
					{
					}
				}
			}
			return 0;
		}
		if (ctx.protocol == "udp" && !addr.empty() && ctx.netIO)
		{
			auto colon = addr.find_last_of(':');
			if (colon != std::string::npos)
			{
				ctx.netIO->sendRaw(text, addr.substr(0, colon), addr.substr(colon + 1));
				return 1;
			}
		}
		return 0;
	}

	// 普通业务通道名: IODevice::RequestChannel(name, payload, NoResponse) 会直接写入 name。
	// NETIO 在插件边界把它规范化为 NetFrame evt 广播给所有对端。
	if (std::strcmp(channelName, kChannelOut) != 0)
	{
		if (std::strcmp(channelName, kChannelIn) == 0 || channelName[0] == '_')
			return 0;

		nlohmann::json payload;
		if (!TryExtractPluginMessagePayload(data, size, payload))
			return 0;

		nlohmann::json frame;
		frame["type"] = "evt";
		frame["name"] = channelName;
		frame["data"] = payload;
		std::string text = frame.dump();
		return WritePluginChannel(deviceIndex, kChannelOut,
								  reinterpret_cast<const BYTE *>(text.data()),
								  static_cast<unsigned int>(text.size()));
	}

	std::string text = ioui::BytesToString(data, size);

	if (ctx.protocol == "ws")
	{
		if (!ctx.wsServer)
			return 0;
		// 统一语义: out 通道无目标 = 广播给所有对端 (inbound sessions + 已连接 outbound clients).
		// 定向发送请用 _sendto 通道.
		ctx.wsServer->Broadcast(text);
		for (auto &kv : ctx.outboundWs)
			if (kv.second && kv.second->IsConnected())
				kv.second->Send(text);
		return 1;
	}
	if (ctx.protocol == "tcp")
	{
		if (!ctx.tcpServer)
			return 0;
		ctx.tcpServer->Broadcast(text);
		for (auto &kv : ctx.outboundTcp)
			if (kv.second && kv.second->IsConnected())
				kv.second->Send(text);
		return 1;
	}
	if (ctx.protocol == "udp")
	{
		if (!ctx.netIO)
			return 0;
		// 统一语义: out 通道无目标 = 扇出到 remotes 列表. remotes 为空则丢弃本帧.
		if (ctx.remotes.empty())
			return 0;
		for (auto &hp : ctx.remotes)
			ctx.netIO->sendRaw(text, hp.first, std::to_string(hp.second));
		return 1;
	}
	return 0;
}

IOUI_API int IOUI_CALL SetPluginChannelDispatcher(uint8 deviceIndex, PluginChannelDispatcher dispatcher, void *userData)
{
	auto &ctx = deviceContexts[deviceIndex];
	return ctx.channelBinding.SetDispatcher(dispatcher, userData);
}
