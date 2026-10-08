/** Copyright (c) 2018 Hefei And Technology Co.,Ltd
 *  Author: MrBaoquan
 *  CreateTime: 2026-06-03
 *  Email: mrma617@gmail.com
 */
#include "YDLDevice.h"
#include "Paths.hpp"
#include "IOUIPlatform.h"
#include "rapidxml/rapidxml.hpp"
#include "rapidxml/rapidxml_utils.hpp"
#include <sstream>
#include <iostream>
#include <chrono>
#include <fstream>
#include <ctime>
#include <cstring>

#if IOUI_PLATFORM_ANDROID
#include <android/log.h>
#define YDL_LOGI(...) do { char _b[512]; snprintf(_b, sizeof(_b), __VA_ARGS__); __android_log_print(ANDROID_LOG_INFO, "IOUI-MP-YDL", "%s", _b); } while(0)
#define YDL_LOGE(...) do { char _b[512]; snprintf(_b, sizeof(_b), __VA_ARGS__); __android_log_print(ANDROID_LOG_ERROR, "IOUI-MP-YDL", "%s", _b); } while(0)
#else
#define YDL_LOGI(...) do { char _b[512]; snprintf(_b, sizeof(_b), __VA_ARGS__); YDLDevice::AppendLog(_b); } while(0)
#define YDL_LOGE(...) do { char _b[512]; snprintf(_b, sizeof(_b), __VA_ARGS__); YDLDevice::AppendLog(_b); } while(0)
#endif

YDLDevice& YDLDevice::Instance()
{
    static YDLDevice instance;
    return instance;
}

YDLDevice::YDLDevice()
{
}

YDLDevice::~YDLDevice()
{
    Exit();
}

void YDLDevice::AppendLog(const char* line)
{
    if (!line)
        return;

    static std::mutex logMutex;
    std::lock_guard<std::mutex> lock(logMutex);

#ifdef _WIN32
    OutputDebugStringA(line);
#endif

    try
    {
        const std::string dir = DevelopHelper::Paths::Instance().GetLogDir();
        if (dir.empty())
            return;
#ifdef _WIN32
        // Logs 目录可能尚不存在 (插件日志此前没有落盘通道, 宿主也不会为它建)
        CreateDirectoryA(dir.c_str(), nullptr);
#endif
        const std::string path = dir + "MP-YDL.log";

        // 简单封顶 (2MB): 超过则截断重写, 避免长期运行无限增长
        {
            std::ifstream probe(path, std::ios::binary | std::ios::ate);
            if (probe.is_open() && probe.tellg() > 2 * 1024 * 1024)
            {
                probe.close();
                std::ofstream trunc(path, std::ios::trunc);
            }
        }

        std::ofstream ofs(path, std::ios::app);
        if (!ofs.is_open())
            return;

        std::time_t t = std::time(nullptr);
        std::tm tmv{};
#ifdef _WIN32
        localtime_s(&tmv, &t);
#else
        localtime_r(&t, &tmv);
#endif
        char ts[32] = {0};
        std::strftime(ts, sizeof(ts), "%Y-%m-%d %H:%M:%S", &tmv);

        ofs << ts << " " << line;
        const std::size_t n = std::strlen(line);
        if (n == 0 || line[n - 1] != '\n')
            ofs << "\n";
    }
    catch (...)
    {
        /* 日志失败不得影响设备逻辑 */
    }
}

int YDLDevice::InitDevice(int devID)
{
    using namespace rapidxml;
    using namespace DevelopHelper;

    // 幂等: 重复 OpenDevice 不应重复开线程/重复 bind
    if (started)
        return 1;

    std::string file_path = Paths::Instance().GetConfigDir() + "MP-YDL/config.xml";

    xml_document<> doc;
    try
    {
        file<> fdoc(file_path.data());
        doc.parse<0>(fdoc.data());

        // 逐级判空: 配置缺失/结构不符只应"打不开设备", 不应崩溃。
        xml_node<>* root = doc.first_node("MPRoot");
        if (!root)
        {
            YDL_LOGE("MP-YDL config error: <MPRoot> not found in %s\n", file_path.c_str());
            return 0;
        }
        xml_node<>* dev = root->first_node("YDLDevice");
        for (int i = 0; i < devID && dev; ++i)
        {
            dev = dev->next_sibling("YDLDevice");
        }
        if (!dev)
        {
            YDL_LOGE("MP-YDL config error: no <YDLDevice> node for index %d in %s\n", devID, file_path.c_str());
            return 0;
        }

        // Read UDP config
        xml_node<>* udpNode = dev->first_node("UDP");
        if (udpNode)
        {
            xml_attribute<>* aIp = udpNode->first_attribute("ip");
            xml_attribute<>* aPort = udpNode->first_attribute("port");
            xml_attribute<>* aLocal = udpNode->first_attribute("localPort");
            if (aIp) remoteIP = aIp->value();
            if (aPort) remotePort = std::atoi(aPort->value());
            if (aLocal) localPort = std::atoi(aLocal->value());
        }
        else
        {
            YDL_LOGE("MP-YDL config warning: <UDP> missing, using defaults %s:%d local %d\n",
                     remoteIP.c_str(), remotePort, localPort);
        }

        // Initialize UDP socket via boost::asio
        boost::system::error_code ec;
        udpSocket_.open(boost::asio::ip::udp::v4(), ec);
        if (ec)
        {
            YDL_LOGE("MP-YDL: socket open failed: %s\n", ec.message().c_str());
            return 0;
        }
        // 不设 SO_REUSEADDR: 在 Windows 上它允许**其它进程抢占**同一端口,
        // 会使本插件无法独占协议端口 (实测: 另开进程仍能绑到同一端口),
        // 多实例还会静默共享端口。设备桥应独占自己的端口。
        udpSocket_.bind(
            boost::asio::ip::udp::endpoint(boost::asio::ip::udp::v4(), localPort), ec);
        // 端口占用必须说出来, 否则表现为"启动了但收不到任何回应", 极难排查
        if (ec)
        {
            YDL_LOGE("MP-YDL: bind %d failed: %s (收不到对端消息, 仍可发送)\n",
                     localPort, ec.message().c_str());
            bindOk = false;
        }
        else
        {
            bindOk = true;
        }
        udpSocket_.non_blocking(true, ec);

        remoteEndpoint_ = boost::asio::ip::udp::endpoint(
            boost::asio::ip::make_address(remoteIP, ec), static_cast<unsigned short>(remotePort));
        if (ec)
        {
            YDL_LOGE("MP-YDL config error: bad remote address %s: %s\n",
                     remoteIP.c_str(), ec.message().c_str());
            return 0;
        }

        // Start receive thread
        recvExit_ = false;
        recvThread_ = std::thread(&YDLDevice::ReceiveLoop, this);
        started = true;

        YDL_LOGI("MP-YDL initialized: local=%d(%s), remote=%s:%d\n",
                 localPort, bindOk ? "bound" : "BIND FAILED", remoteIP.c_str(), remotePort);
        return 1;
    }
    catch (const std::exception& error)
    {
        // 插件不得终止宿主: 只报告失败, 由宿主决定是否禁用该设备。
        // 旧实现在 Windows 下 MessageBox + exit(-1), 会连 IOStudio 一起杀掉。
        YDL_LOGE("MP-YDL config error: %s (%s)\n", error.what(), file_path.c_str());
        return 0;
    }
}

void YDLDevice::StartHeartbeat()
{
    if (heartbeatRunning.exchange(true))
        return; // 已在跑
    heartbeatThread = std::thread([this]() {
        while (heartbeatRunning)
        {
            SendHeartbeat();
            std::this_thread::sleep_for(std::chrono::milliseconds(heartbeatIntervalMs));
        }
    });
}

// 电缸节流线程: 协议建议 "间隔 50ms 发送, 需新建线程"。
// 之前按"值变化即发", 60fps 连续曲线下实测平均 22ms/条 (约 45Hz), 超发 2 倍以上。
// 这里只保留最新目标值, 到点后若与上次不同才发, 既节流又不丢最终值。
void YDLDevice::CylinderLoop()
{
    while (cylinderRunning)
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(cylinderIntervalMs));
        if (!cylinderRunning)
            break;

        std::vector<float> toSend;
        {
            std::lock_guard<std::mutex> lock(cylinderMutex);
            if (!cylinderDirty)
                continue;
            toSend = pendingCylinder;
            cylinderDirty = false;
        }
        if (toSend == lastSentCylinder)
            continue;

        std::ostringstream oss;
        oss << "{\"HeightRatioList\":[";
        for (size_t i = 0; i < toSend.size(); ++i)
        {
            if (i > 0) oss << ",";
            oss << toSend[i];
        }
        oss << "]}";
        std::string msg = BuildNetMsgJson(YDLCmd::Cylinder, oss.str());
        SendToRemote(msg.c_str(), static_cast<int>(msg.size()));
        lastSentCylinder = toSend;
    }
}

void YDLDevice::Exit()
{
    heartbeatRunning = false;
    if (heartbeatThread.joinable())
    {
        heartbeatThread.join();
    }

    cylinderRunning = false;
    if (cylinderThread.joinable())
    {
        cylinderThread.join();
    }

    recvExit_ = true;
    boost::system::error_code ec;
    if (udpSocket_.is_open())
    {
        udpSocket_.cancel(ec);
        udpSocket_.close(ec);
    }
    if (recvThread_.joinable())
        recvThread_.join();
    udpSocket_ = boost::asio::ip::udp::socket(ioContext_);

    started = false;
    bindOk = false;
    {
        std::lock_guard<std::mutex> lock(cylinderMutex);
        pendingCylinder.clear();
        lastSentCylinder.clear();
        cylinderDirty = false;
    }
}

void YDLDevice::Reset()
{
    keyState = 0;
    currentGameState = YDLGameState::NULL_STATE;
    currentCoins = 0;
    needCoins = 0;
}

// ========== JSON helpers ==========
//
// 协议规定 NetMsgJson.Para 是"一个字符串", 其内容本身又是一段 JSON。
// 因此 Para 写进外层报文时必须做 JSON 字符串转义, 否则产出非法 JSON:
//   错误: {"Cmd":"GamePlatform_GameState","Para":"{"GameState":"Ready"}"}
//   正确: {"Cmd":"GamePlatform_GameState","Para":"{\"GameState\":\"Ready\"}"}
// 之前的实现直接拼接, 实测 97% 的报文无法被任何标准 JSON 解析器解析。

std::string YDLDevice::JsonEscape(const std::string& in)
{
    std::string out;
    out.reserve(in.size() + 8);
    for (unsigned char c : in)
    {
        switch (c)
        {
        case '"':  out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\b': out += "\\b"; break;
        case '\f': out += "\\f"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (c < 0x20)
            {
                char buf[8];
                snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned>(c));
                out += buf;
            }
            else
            {
                out += static_cast<char>(c);
            }
        }
    }
    return out;
}

std::string YDLDevice::JsonUnescape(const std::string& in)
{
    std::string out;
    out.reserve(in.size());
    for (size_t i = 0; i < in.size(); ++i)
    {
        if (in[i] != '\\' || i + 1 >= in.size())
        {
            out += in[i];
            continue;
        }
        char n = in[++i];
        switch (n)
        {
        case 'n': out += '\n'; break;
        case 't': out += '\t'; break;
        case 'r': out += '\r'; break;
        case 'b': out += '\b'; break;
        case 'f': out += '\f'; break;
        case '"': out += '"'; break;
        case '\\': out += '\\'; break;
        case '/': out += '/'; break;
        case 'u':
            // \uXXXX: 仅按 ASCII 还原 (本协议字段均为 ASCII)
            if (i + 4 < in.size())
            {
                unsigned code = 0;
                bool ok = true;
                for (int k = 1; k <= 4; ++k)
                {
                    char h = in[i + k];
                    unsigned d;
                    if (h >= '0' && h <= '9') d = static_cast<unsigned>(h - '0');
                    else if (h >= 'a' && h <= 'f') d = static_cast<unsigned>(h - 'a' + 10);
                    else if (h >= 'A' && h <= 'F') d = static_cast<unsigned>(h - 'A' + 10);
                    else { ok = false; break; }
                    code = code * 16 + d;
                }
                if (ok)
                {
                    if (code < 0x80) out += static_cast<char>(code);
                    i += 4;
                }
                else out += "\\u";
            }
            else out += "\\u";
            break;
        default: out += '\\'; out += n; break;
        }
    }
    return out;
}

/// 取 JSON 字符串字段, 容忍字段名/冒号间的空白, 并处理 \" 转义。
bool YDLDevice::TryGetJsonString(const std::string& json, const char* field, std::string& out)
{
    if (!field) return false;
    const std::string key = std::string("\"") + field + "\"";
    size_t p = json.find(key);
    if (p == std::string::npos) return false;
    p = json.find(':', p + key.size());
    if (p == std::string::npos) return false;
    ++p;
    while (p < json.size() && (json[p] == ' ' || json[p] == '\t' || json[p] == '\r' || json[p] == '\n')) ++p;
    if (p >= json.size() || json[p] != '"') return false;
    ++p;
    std::string raw;
    for (; p < json.size(); ++p)
    {
        if (json[p] == '\\' && p + 1 < json.size())
        {
            raw += json[p];
            raw += json[p + 1];
            ++p;
            continue;
        }
        if (json[p] == '"') break;
        raw += json[p];
    }
    out = JsonUnescape(raw);
    return true;
}

std::string YDLDevice::BuildNetMsgJson(const std::string& cmd, const std::string& para)
{
    std::ostringstream oss;
    oss << "{\"Cmd\":\"" << JsonEscape(cmd) << "\"";
    if (!para.empty())
    {
        oss << ",\"Para\":\"" << JsonEscape(para) << "\"";
    }
    oss << "}";
    return oss.str();
}

// ========== Send Commands ==========

void YDLDevice::SendHeartbeat()
{
    std::string msg = BuildNetMsgJson(YDLCmd::Heart);
    SendToRemote(msg.c_str(), static_cast<int>(msg.size()));
}

void YDLDevice::SendGameState(const std::string& state)
{
    currentGameState = state;
    std::string para = "{\"GameState\":\"" + state + "\"}";
    std::string msg = BuildNetMsgJson(YDLCmd::GameState, para);
    SendToRemote(msg.c_str(), static_cast<int>(msg.size()));
}

void YDLDevice::SendPlatformEffect(const std::string& effectType, bool isOpen, int intensity, const std::string& customFlagID)
{
    std::ostringstream oss;
    oss << "{\"EffectType\":\"" << JsonEscape(effectType)
        << "\",\"EffectData\":{\"IsOpen\":" << (isOpen ? "true" : "false");
    // 协议规定 Intensity 为 0-100。宿主 DO 在"开关型"用法下只有 0/1,
    // 此时 1 表示的是"开"而不是 1% 强度, 因此不发送 Intensity, 让对端用默认强度。
    // 只有在确实携带了 >1 的工程量时才作为强度下发。
    int effectiveIntensity = 0;
    if (isOpen && intensity > 1)
    {
        effectiveIntensity = intensity > 100 ? 100 : intensity;
        oss << ",\"Intensity\":" << effectiveIntensity;
    }
    if (!customFlagID.empty())
    {
        oss << ",\"CustomFlagID\":\"" << JsonEscape(customFlagID) << "\"";
    }
    oss << "}}";

    // 记录风扇/水 的当前状态: 香味走 CustomMixEffect, 需要带上当前值,
    // 否则会把刚刚手动打开的风扇/水覆盖掉。
    if (effectType == YDLEffectType::Wind)
        lastFanStrength = isOpen ? (effectiveIntensity > 0 ? effectiveIntensity / 100.0f : 1.0f) : 0.0f;
    else if (effectType == YDLEffectType::Water)
        lastWaterOpen = isOpen;

    std::string msg = BuildNetMsgJson(YDLCmd::PlatformEffect, oss.str());
    SendToRemote(msg.c_str(), static_cast<int>(msg.size()));
}

void YDLDevice::SendMixEffect(float fanStrength, bool waterOpen, bool smellOpen)
{
    std::ostringstream oss;
    oss << "{\"EffectType\":\"CustomMixEffect\",\"EffectData\":{\"FanStrength\":" << fanStrength
        << ",\"WaterOpen\":" << (waterOpen ? "true" : "false")
        << ",\"SmellOpen\":" << (smellOpen ? "true" : "false") << "}}";

    std::string msg = BuildNetMsgJson(YDLCmd::PlatformEffect, oss.str());
    SendToRemote(msg.c_str(), static_cast<int>(msg.size()));
}

void YDLDevice::SendSmellEffect(bool smellOpen)
{
    // 香味只能通过 CustomMixEffect 下发, 而该命令同时携带风扇/水。
    // 旧实现写死 FanStrength=0 / WaterOpen=false, 会把已开的风扇/水一起关掉。
    SendMixEffect(lastFanStrength, lastWaterOpen, smellOpen);
}

void YDLDevice::SendCylinder(const std::vector<float>& heightRatioList)
{
    // 只登记"最新目标值", 由 CylinderLoop 按 >=50ms 的最小间隔节流发送。
    {
        std::lock_guard<std::mutex> lock(cylinderMutex);
        pendingCylinder = heightRatioList;
        cylinderDirty = true;
    }
    if (!cylinderRunning.exchange(true))
    {
        cylinderThread = std::thread(&YDLDevice::CylinderLoop, this);
    }
}

void YDLDevice::SendUserInfo(int score, const std::string& name, int ranking)
{
    std::ostringstream oss;
    oss << "{\"Score\":" << score;
    if (!name.empty())
    {
        oss << ",\"Name\":\"" << name << "\"";
    }
    if (ranking > 0)
    {
        oss << ",\"Ranking\":" << ranking;
    }
    oss << "}";

    std::string msg = BuildNetMsgJson(YDLCmd::UserInfo, oss.str());
    SendToRemote(msg.c_str(), static_cast<int>(msg.size()));
}

void YDLDevice::SendGameAchievement(int score, bool isVictory, int victoryDuration, int headShotCount, const std::string& grade, const std::string& name, int ranking)
{
    std::ostringstream oss;
    oss << "{\"Score\":" << score;
    if (!name.empty())
    {
        oss << ",\"Name\":\"" << name << "\"";
    }
    if (ranking > 0)
    {
        oss << ",\"Ranking\":" << ranking;
    }
    oss << ",\"IsVictory\":" << (isVictory ? "true" : "false");
    if (victoryDuration > 0)
    {
        oss << ",\"VictoryDuration\":" << victoryDuration;
    }
    if (headShotCount > 0)
    {
        oss << ",\"HeadShotCount\":" << headShotCount;
    }
    if (!grade.empty())
    {
        oss << ",\"Grade\":\"" << grade << "\"";
    }
    oss << "}";

    std::string msg = BuildNetMsgJson(YDLCmd::GameAchievement, oss.str());
    SendToRemote(msg.c_str(), static_cast<int>(msg.size()));
}

void YDLDevice::SendContinueGameCoinInfo(int needCoins, int currentCoins)
{
    std::ostringstream oss;
    oss << "{\"NeedCoins\":" << needCoins << ",\"CurrentCoins\":" << currentCoins << "}";

    std::string msg = BuildNetMsgJson(YDLCmd::ContinueGameCoinInfo, oss.str());
    SendToRemote(msg.c_str(), static_cast<int>(msg.size()));
}

void YDLDevice::SendGameParaResponse(int language, int difficultyLevel, int gameLevel, int playerVSMode, int deviceID)
{
    std::ostringstream oss;
    oss << "{\"Language\":" << language
        << ",\"DifficultyLevel\":" << difficultyLevel
        << ",\"GameLevel\":" << gameLevel
        << ",\"PlayerVSMode\":" << playerVSMode
        << ",\"DeviceID\":" << deviceID << "}";

    std::string msg = BuildNetMsgJson(YDLCmd::GamePara, oss.str());
    SendToRemote(msg.c_str(), static_cast<int>(msg.size()));
}

void YDLDevice::SendRawMessage(const std::string& cmd, const std::string& para)
{
    std::string msg = BuildNetMsgJson(cmd, para);
    SendToRemote(msg.c_str(), static_cast<int>(msg.size()));
}

// ========== Receive Handling ==========

// 从 JSON 里取整数字段 (容忍可选引号与空白)
static bool TryGetJsonInt(const std::string& json, const char* field, long& out)
{
    std::string key = std::string("\"") + field + "\"";
    size_t p = json.find(key);
    if (p == std::string::npos) return false;
    p = json.find(':', p + key.size());
    if (p == std::string::npos) return false;
    ++p;
    while (p < json.size() && (json[p] == ' ' || json[p] == '\t' || json[p] == '"')) ++p;
    size_t q = p;
    while (q < json.size() && (isdigit(static_cast<unsigned char>(json[q])) || json[q] == '-')) ++q;
    if (q == p) return false;
    try { out = std::stol(json.substr(p, q - p)); return true; }
    catch (...) { return false; }
}

// Parse JSON content, update internal state, and dispatch callback directly
// (called from ReceiveLoop thread, like Simulator's push model)
//
// 注意: 协议规定 Para 是"转义后的 JSON 字符串"。
// 这里必须**先反转义**再解析内部字段, 否则无法解析规范对端发来的报文
// (旧实现假定未转义, 与协议相反 —— 只修发送侧会造成收发不对称)。
void YDLDevice::HandleReceivedMessage(const std::string& content)
{
    try
    {
        std::string cmd;
        if (!TryGetJsonString(content, "Cmd", cmd) || cmd.empty())
            return;

        std::string para;
        TryGetJsonString(content, "Para", para);

        // Update internal state
        if (cmd == YDLCmd::KeyState)
        {
            long kv = 0;
            if (TryGetJsonInt(para, "KeyValue", kv))
                keyState.store(static_cast<unsigned int>(kv));
        }
        else if (cmd == YDLCmd::ContinueGameCoinInfo)
        {
            long nc = 0, cc = 0;
            if (TryGetJsonInt(para, "NeedCoins", nc)) needCoins = static_cast<int>(nc);
            if (TryGetJsonInt(para, "CurrentCoins", cc)) currentCoins = static_cast<int>(cc);
        }
        else if (cmd == YDLCmd::GameState)
        {
            std::string st;
            if (TryGetJsonString(para, "GameState", st))
                currentGameState = st;
        }

        // Push event to host immediately
        {
            std::lock_guard<std::mutex> lock(callbackMutex);
            if (messageCallback)
            {
                messageCallback(cmd, para);
            }
        }
    }
    catch (const std::exception& e)
    {
        YDL_LOGE("MP-YDL parse error: %s\n", e.what());
    }
}

void YDLDevice::SetMessageCallback(OnMessageReceivedDelegate callback)
{
    std::lock_guard<std::mutex> lock(callbackMutex);
    messageCallback = callback;
}

unsigned int YDLDevice::GetKeyState() const
{
    return keyState.load();
}

std::string YDLDevice::GetGameState() const
{
    return currentGameState;
}

int YDLDevice::GetCurrentCoins() const
{
    return currentCoins;
}

int YDLDevice::GetNeedCoins() const
{
    return needCoins;
}

// ========== boost::asio helpers ==========

void YDLDevice::SendToRemote(const char* data, int len)
{
    if (!data || len <= 0)
        return;
    if (!udpSocket_.is_open())
    {
        YDL_LOGE("MP-YDL: send skipped, socket not open\n");
        return;
    }
    boost::system::error_code ec;
    udpSocket_.send_to(
        boost::asio::buffer(data, static_cast<std::size_t>(len)),
        remoteEndpoint_, 0, ec);
    if (ec)
    {
        // 发送失败必须可见, 否则表现为"编排在跑但设备没反应"
        YDL_LOGE("MP-YDL: send_to %s:%d failed: %s\n",
                 remoteIP.c_str(), remotePort, ec.message().c_str());
    }
}

void YDLDevice::ReceiveLoop()
{
    while (!recvExit_)
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        if (!udpSocket_.is_open())
            continue;

        boost::asio::ip::udp::endpoint sender;
        boost::system::error_code ec;
        std::size_t n = udpSocket_.receive_from(
            boost::asio::buffer(recvBuf_), sender, 0, ec);
        if (!ec && n > 0)
        {
            HandleReceivedMessage(std::string(recvBuf_.data(), n));
        }
    }
}
