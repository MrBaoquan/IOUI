/** Copyright (c) 2018 Hefei And Technology Co.,Ltd
 *  Author: MrBaoquan
 *  CreateTime: 2018-5-16 10:44
 *  Email: mrma617@gmail.com
 */

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <winsock2.h>
#include <ws2tcpip.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <map>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "IOUI.h"
#include "IOUIChannelHelper.hpp"
#include "IOUILog.hpp"
#include "Paths.hpp"
#include "Util.hpp"

#pragma comment(lib, "ws2_32.lib")

namespace dh = DevelopHelper;

namespace
{
    constexpr size_t kCommonControlCount = 16;
    constexpr size_t kEffectCount = 7;
    constexpr size_t kDoorCount = 4;
    constexpr size_t kPoseCount = 3;
    constexpr size_t kDoCount = 32;
    constexpr size_t kDiCount = 48;
    constexpr size_t kAdCount = 32;
    constexpr short kInvalidAngle = static_cast<short>(-32768);
    constexpr short kDefaultAngleLimit = 25;
    constexpr short kDoorClosedThreshold = 5;
    constexpr short kDoorFullyOpenAngle = 270;
    constexpr short kDoorMotionDeltaThreshold = 1;
    constexpr size_t kPrimaryDoorIndex = 0;
    constexpr size_t kChannelDuration = 0;
    constexpr size_t kChannelPitch = 1;
    constexpr size_t kChannelYaw = 2;
    constexpr size_t kChannelRoll = 3;
    constexpr size_t kChannelX = 4;
    constexpr size_t kChannelY = 5;
    constexpr size_t kChannelZ = 6;
    constexpr size_t kChannelAngle = 7;
    constexpr size_t kChannelSpeed = 8;
    constexpr size_t kChannelReset = 9;
    constexpr size_t kChannelEffectBase = 16;

    constexpr size_t kDiSystemReady = 0;
    constexpr size_t kDiMotionEnabled = 1;
    constexpr size_t kDiEffectEnabled = 2;
    constexpr size_t kDiEffectBase = 16;
    constexpr size_t kDiDoorOpened = 35;
    constexpr size_t kDiDoorClosed = 36;
    constexpr size_t kDiDoorOpening = 37;
    constexpr size_t kDiDoorClosing = 38;

    constexpr size_t kAdDoorPositionPercent = 16;
    constexpr size_t kAdDoorAngle = 17;

    enum PoseIndex : size_t
    {
        Pitch = 0,
        Yaw,
        Roll,
    };

    enum EffectIndex : size_t
    {
        Water = 0,
        Snow,
        Wind,
        Fog,
        Hot,
        Light,
        Vibrate,
    };

    const std::array<const char*, kEffectCount> kEffectNames = {
        "water", "snow", "wind", "fog", "hot", "light", "vibrate"
    };

    const char* kChannelIn = "in";
    const char* kChannelOut = "out";
    const char* kChannelPlayerOut = "player.out";
    const char* kChannelEvent = ioui::ReservedChannels::Event;
    const char* kChannelCapabilities = ioui::ReservedChannels::Capabilities;
    const char* kChannelRpcReq = ioui::ReservedChannels::RpcRequest;

    struct WsaRuntime
    {
        WsaRuntime()
        {
            WSADATA wsaData{};
            valid = (WSAStartup(MAKEWORD(2, 2), &wsaData) == 0);
        }

        ~WsaRuntime()
        {
            if (valid)
            {
                WSACleanup();
            }
        }

        bool valid = false;
    };

    WsaRuntime g_wsaRuntime;
    DeviceInfo g_deviceInfo;

    struct DeviceContext
    {
        SOCKET recvSocket = INVALID_SOCKET;
        sockaddr_in platformRemote{};
        sockaddr_in playerRemote{};
        std::thread recvThread;
        std::atomic<bool> running{ false };
        std::mutex mutex;

        std::array<short, kDoCount> lastDO{};
        std::array<BYTE, kDiCount> diStatus{};
        std::array<short, kAdCount> adStatus{};
        std::array<short, kEffectCount> effectStatus{};
        std::array<short, kPoseCount> poseStatus{};
        std::array<short, kPoseCount> poseLimits{};
        std::array<short, kDoorCount> doorAngles{};

        ioui::PluginChannelBinding channelBinding;

        std::string remoteIp = "127.0.0.1";
        uint16_t platformPort = 5501;
        uint16_t playerPort = 18888;
        uint16_t listenPort = 0;
        short doorOpenThreshold = 5;
        bool enablePlayerPort = true;
        std::string primaryDoorState = "closed";
    };

    struct PendingEvent
    {
        std::string eventName;
        std::string payloadJson;
    };

    std::vector<PendingEvent> UpdateDoorStatusLocked(DeviceContext& context, const std::string& packet);

    std::map<uint8, DeviceContext> g_contexts;
    std::mutex g_contextsMutex;

    std::string GetConfigPath()
    {
        return dh::Paths::Instance().GetModuleDir() + "Config\\FXK\\config.ini";
    }

    std::string GetConfigString(const char* section, const std::string& key, const char* defaultValue, const std::string& configPath)
    {
        char value[MAX_PATH] = { 0 };
        GetPrivateProfileStringA(section, key.c_str(), defaultValue, value, MAX_PATH, configPath.c_str());
        return value;
    }

    void BuildRemoteAddress(sockaddr_in& address, const std::string& ip, uint16_t port)
    {
        std::memset(&address, 0, sizeof(address));
        address.sin_family = AF_INET;
        address.sin_port = htons(port);
        inet_pton(AF_INET, ip.c_str(), &address.sin_addr);
    }

    double NormalizeByLimit(short value, short limit)
    {
        const short safeLimit = std::max<short>(1, limit);
        const double normalized = static_cast<double>(value) / static_cast<double>(safeLimit);
        return std::max(-1.0, std::min(1.0, normalized));
    }

    std::string FormatPoseCommand(const DeviceContext& context)
    {
        std::ostringstream oss;
        oss << "yaw:" << NormalizeByLimit(context.poseStatus[Yaw], context.poseLimits[Yaw]);
        oss << ' ';
        oss << "pitch:" << NormalizeByLimit(context.poseStatus[Pitch], context.poseLimits[Pitch]);
        oss << ' ';
        oss << "roll:" << NormalizeByLimit(context.poseStatus[Roll], context.poseLimits[Roll]);
        return oss.str();
    }

    short ClampPercentFromAngle(short angle)
    {
        const int clampedAngle = std::max<int>(0, std::min<int>(kDoorFullyOpenAngle, angle));
        return static_cast<short>((clampedAngle * 100) / kDoorFullyOpenAngle);
    }

    std::string BuildCapabilitiesJson(const DeviceContext& context)
    {
        std::ostringstream oss;
        oss << "{"
            << "\"plugin_name\":\"FXK\"," 
            << "\"protocol_version\":\"motion-channel-v1\"," 
            << "\"supports_core_motion\":true," 
            << "\"supports_motion_axes\":[\"pitch\",\"yaw\",\"roll\"]," 
            << "\"supports_common_controls\":[\"reset\"]," 
            << "\"supports_effect_channels\":[\"water\",\"snow\",\"wind\",\"fog\",\"hot\",\"light\",\"vibrate\"]," 
            << "\"supports_mech_channels\":[]," 
            << "\"supports_hw_aux_channels\":[]," 
            << "\"supports_di_channels\":[\"system_ready\",\"door_opened\",\"door_closed\",\"door_opening\",\"door_closing\"]," 
            << "\"supports_ad_channels\":[\"door_position_percent\",\"door_angle\"]," 
            << "\"supports_event_feedback\":true," 
            << "\"private_channel_start\":64," 
            << "\"notes\":\"pitch/yaw/roll 输入为工程角度，插件内部按 lim_pitch/lim_yaw/lim_roll 转为 UDP 归一化值；门控标准反馈当前以 door1 为标准映射，door1~door4 原始角度仍通过 in/_event 上送。\"," 
            << "\"channels\":["
            << "{\"name\":\"in\",\"direction\":\"plugin_to_host\",\"contentType\":\"text/plain\",\"mode\":\"stream\"},"
            << "{\"name\":\"out\",\"direction\":\"host_to_plugin\",\"contentType\":\"text/plain\",\"mode\":\"command\"},"
            << "{\"name\":\"player.out\",\"direction\":\"host_to_plugin\",\"contentType\":\"text/plain\",\"mode\":\"command\"},"
            << "{\"name\":\"_event\",\"direction\":\"plugin_to_host\",\"contentType\":\"application/json\",\"mode\":\"event\"},"
            << "{\"name\":\"_capabilities\",\"direction\":\"bidirectional\",\"contentType\":\"application/json\",\"mode\":\"request\"},"
            << "{\"name\":\"_rpc.req\",\"direction\":\"host_to_plugin\",\"contentType\":\"application/json\",\"mode\":\"request\"},"
            << "{\"name\":\"_rpc.res\",\"direction\":\"plugin_to_host\",\"contentType\":\"application/json\",\"mode\":\"response\"}"
            << "],"
            << "\"motion\":{"
            << "\"channel_range\":["
            << "{\"channel\":\"OAxis_01\",\"min\":" << -context.poseLimits[Pitch] << ",\"max\":" << context.poseLimits[Pitch] << ",\"unit\":\"deg\"},"
            << "{\"channel\":\"OAxis_02\",\"min\":" << -context.poseLimits[Yaw] << ",\"max\":" << context.poseLimits[Yaw] << ",\"unit\":\"deg\"},"
            << "{\"channel\":\"OAxis_03\",\"min\":" << -context.poseLimits[Roll] << ",\"max\":" << context.poseLimits[Roll] << ",\"unit\":\"deg\"}"
            << "],"
            << "\"ui\":{"
            << "\"axes\":["
            << "{\"channel\":1,\"key\":\"OAxis_01\",\"label\":\"俯仰\",\"unit\":\"°\",\"min\":" << -context.poseLimits[Pitch] << ",\"max\":" << context.poseLimits[Pitch] << ",\"step\":0.5,\"neutral\":0,\"presets\":[2,-2]},"
            << "{\"channel\":2,\"key\":\"OAxis_02\",\"label\":\"偏航\",\"unit\":\"°\",\"min\":" << -context.poseLimits[Yaw] << ",\"max\":" << context.poseLimits[Yaw] << ",\"step\":0.5,\"neutral\":0,\"presets\":[2,-2]},"
            << "{\"channel\":3,\"key\":\"OAxis_03\",\"label\":\"横滚\",\"unit\":\"°\",\"min\":" << -context.poseLimits[Roll] << ",\"max\":" << context.poseLimits[Roll] << ",\"step\":0.5,\"neutral\":0,\"presets\":[2,-2]}"
            << "],"
            << "\"reset\":{\"channel\":9,\"key\":\"OAxis_09\",\"label\":\"回中复位\"},"
            << "\"feedback\":{\"di\":[{\"key\":\"Button_00\",\"label\":\"SystemReady\",\"role\":\"ready\"}],\"ad\":[]},"
            << "\"notes\":\"FXK 无 Z/位移轴；门控反馈请在输出调试/接口调试查看。\""
            << "}"
            << "}";

        if (context.enablePlayerPort)
        {
            oss << ",\"player_port_enabled\":true";
        }

        oss << "}";
        return oss.str();
    }

    std::string ExtractJsonStringField(const std::string& json, const char* fieldName)
    {
        if (!fieldName)
        {
            return std::string();
        }

        const std::string token = std::string("\"") + fieldName + "\"";
        const auto fieldPos = json.find(token);
        if (fieldPos == std::string::npos)
        {
            return std::string();
        }

        const auto colonPos = json.find(':', fieldPos + token.size());
        if (colonPos == std::string::npos)
        {
            return std::string();
        }

        const auto firstQuote = json.find('"', colonPos + 1);
        if (firstQuote == std::string::npos)
        {
            return std::string();
        }

        const auto secondQuote = json.find('"', firstQuote + 1);
        if (secondQuote == std::string::npos)
        {
            return std::string();
        }

        return json.substr(firstQuote + 1, secondQuote - firstQuote - 1);
    }

    int SendUdpText(const sockaddr_in& remote, const std::string& payload)
    {
        SOCKET socketHandle = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (socketHandle == INVALID_SOCKET)
        {
            IOUI_LOGE("FXK send: socket() failed, WSA=%d", WSAGetLastError());
            return 0;
        }

        const int sent = sendto(
            socketHandle,
            payload.c_str(),
            static_cast<int>(payload.size()),
            0,
            reinterpret_cast<const sockaddr*>(&remote),
            sizeof(remote));

        if (sent == SOCKET_ERROR)
        {
            // 发送失败必须可见, 否则表现为"编排在跑但设备没反应"
            char ip[64] = {0};
            inet_ntop(AF_INET, &remote.sin_addr, ip, sizeof(ip));
            IOUI_LOGE("FXK send -> %s:%u failed, WSA=%d, payload=%.120s",
                      ip, static_cast<unsigned>(ntohs(remote.sin_port)),
                      WSAGetLastError(), payload.c_str());
        }

        closesocket(socketHandle);
        return sent == SOCKET_ERROR ? 0 : 1;
    }

    void DispatchPluginMessage(uint8 deviceIndex, DeviceContext& context, const char* channelName, const std::string& payload)
    {
        if (payload.empty())
        {
            return;
        }

        context.channelBinding.DispatchText(deviceIndex, channelName, payload);
    }

    void DispatchEvent(uint8 deviceIndex, DeviceContext& context, const std::string& eventName, const std::string& payloadJson)
    {
        if (payloadJson.empty())
        {
            return;
        }

        std::ostringstream oss;
        oss << "{\"evt\":\"" << ioui::EscapeJsonString(eventName) << "\",\"data\":" << payloadJson << "}";
        DispatchPluginMessage(deviceIndex, context, kChannelEvent, oss.str());
    }

    void HandleInboundPayload(uint8 deviceIndex, DeviceContext& context, const std::string& payload)
    {
        if (payload.empty())
        {
            return;
        }

        std::vector<PendingEvent> events;
        {
            std::lock_guard<std::mutex> lock(context.mutex);
            events = UpdateDoorStatusLocked(context, payload);
        }

        DispatchPluginMessage(deviceIndex, context, kChannelIn, payload);
        DispatchEvent(deviceIndex, context, "status", std::string("{\"payload\":\"") + ioui::EscapeJsonString(payload) + "\"}");
        for (const auto& eventInfo : events)
        {
            DispatchEvent(deviceIndex, context, eventInfo.eventName, eventInfo.payloadJson);
        }
    }

    void QueueAckEvent(std::vector<PendingEvent>& events, const std::string& commandName, const std::string& payloadJson)
    {
        std::ostringstream payload;
        payload << "{\"command\":\"" << ioui::EscapeJsonString(commandName) << "\",\"accepted\":true";
        if (!payloadJson.empty())
        {
            payload << ",\"data\":" << payloadJson;
        }
        payload << '}';
        events.push_back({ "ack", payload.str() });
    }

    void UpdatePrimaryDoorFeedbackLocked(DeviceContext& context, short previousAngle, short currentAngle, std::vector<PendingEvent>& events)
    {
        if (currentAngle == kInvalidAngle)
        {
            return;
        }

        const short percent = ClampPercentFromAngle(currentAngle);
        context.adStatus[kAdDoorPositionPercent] = percent;
        context.adStatus[kAdDoorAngle] = currentAngle;

        const bool closed = currentAngle <= kDoorClosedThreshold;
        const bool opened = currentAngle > context.doorOpenThreshold;
        const bool opening = previousAngle != kInvalidAngle
            && currentAngle > previousAngle + kDoorMotionDeltaThreshold
            && !opened;
        const bool closing = previousAngle != kInvalidAngle
            && currentAngle + kDoorMotionDeltaThreshold < previousAngle
            && !closed;

        context.diStatus[kDiDoorOpened] = opened ? 1 : 0;
        context.diStatus[kDiDoorClosed] = closed ? 1 : 0;
        context.diStatus[kDiDoorOpening] = opening ? 1 : 0;
        context.diStatus[kDiDoorClosing] = closing ? 1 : 0;

        std::string nextState = context.primaryDoorState;
        if (opening)
        {
            nextState = "opening";
        }
        else if (closing)
        {
            nextState = "closing";
        }
        else if (opened)
        {
            nextState = "opened";
        }
        else if (closed)
        {
            nextState = "closed";
        }

        if (nextState != context.primaryDoorState)
        {
            std::ostringstream payload;
            payload << "{\"device\":\"door_1\",\"state\":\"" << nextState << "\",\"progress\":" << percent << ",\"angle\":" << currentAngle << "}";
            events.push_back({ "state_changed", payload.str() });
            context.primaryDoorState = nextState;
        }
    }

    std::vector<PendingEvent> UpdateDoorStatusLocked(DeviceContext& context, const std::string& packet)
    {
        std::vector<PendingEvent> events;
        std::stringstream stream(packet);
        std::string segment;

        while (std::getline(stream, segment))
        {
            if (segment.empty())
            {
                continue;
            }

            const auto separator = segment.find(':');
            if (separator == std::string::npos)
            {
                continue;
            }

            const std::string key = segment.substr(0, separator);
            const std::string value = segment.substr(separator + 1);
            if (key.rfind("door", 0) == 0 && key.size() == 5)
            {
                const int doorIndex = key[4] - '1';
                if (doorIndex >= 0 && doorIndex < static_cast<int>(kDoorCount))
                {
                    const short previousAngle = context.doorAngles[doorIndex];
                    const short angle = static_cast<short>(std::atoi(value.c_str()));
                    context.doorAngles[doorIndex] = angle;

                    if (doorIndex == static_cast<int>(kPrimaryDoorIndex))
                    {
                        UpdatePrimaryDoorFeedbackLocked(context, previousAngle, angle, events);
                    }
                }
            }
        }

        return events;
    }

    void ReceiveLoop(uint8 deviceIndex)
    {
        char buffer[1024] = { 0 };

        while (true)
        {
            DeviceContext* context = nullptr;
            {
                std::lock_guard<std::mutex> lock(g_contextsMutex);
                auto it = g_contexts.find(deviceIndex);
                if (it == g_contexts.end())
                {
                    return;
                }
                context = &it->second;
            }

            if (!context->running.load())
            {
                return;
            }

            sockaddr_in from{};
            int fromLength = sizeof(from);
            const int received = recvfrom(
                context->recvSocket,
                buffer,
                sizeof(buffer) - 1,
                0,
                reinterpret_cast<sockaddr*>(&from),
                &fromLength);

            if (received == SOCKET_ERROR)
            {
                const int errorCode = WSAGetLastError();
                if (errorCode == WSAEWOULDBLOCK)
                {
                    std::this_thread::sleep_for(std::chrono::milliseconds(10));
                    continue;
                }

                if (errorCode == WSAENOTSOCK || errorCode == WSAESHUTDOWN)
                {
                    return;
                }

                std::this_thread::sleep_for(std::chrono::milliseconds(50));
                continue;
            }

            buffer[received] = '\0';
            HandleInboundPayload(deviceIndex, *context, std::string(buffer, buffer + received));
        }
    }

    bool OpenReceiver(DeviceContext& context)
    {
        context.recvSocket = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (context.recvSocket == INVALID_SOCKET)
        {
            return false;
        }

        u_long nonBlocking = 1;
        ioctlsocket(context.recvSocket, FIONBIO, &nonBlocking);

        sockaddr_in local{};
        std::memset(&local, 0, sizeof(local));
        local.sin_family = AF_INET;
        local.sin_addr.s_addr = htonl(INADDR_ANY);
        local.sin_port = htons(context.listenPort);

        if (bind(context.recvSocket, reinterpret_cast<const sockaddr*>(&local), sizeof(local)) == SOCKET_ERROR)
        {
            closesocket(context.recvSocket);
            context.recvSocket = INVALID_SOCKET;
            return false;
        }

        return true;
    }
}

IOUI_API DeviceInfo* __stdcall Initialize()
{
    // 统一插件日志: 落点 <DLL目录>/Logs/FXK.log, 级别可用 IOUI_LOG_LEVEL 现场调整
    IOUI::Log::Init("FXK");

    g_deviceInfo.InputCount = static_cast<BYTE>(kDiCount);
    g_deviceInfo.OutputCount = static_cast<BYTE>(kDoCount);
    g_deviceInfo.AxisCount = static_cast<BYTE>(kAdCount);
    IOUI_LOGI("FXK Initialize: DI=%d DO=%d AD=%d (motion-channel-v1)",
              static_cast<int>(kDiCount), static_cast<int>(kDoCount), static_cast<int>(kAdCount));
    return &g_deviceInfo;
}

IOUI_API int __stdcall OpenDevice(uint8 deviceIndex)
{
    if (!g_wsaRuntime.valid)
    {
        return 0;
    }

    std::lock_guard<std::mutex> lock(g_contextsMutex);

    auto& context = g_contexts[deviceIndex];
    if (context.running.load())
    {
        return 1;
    }

    const std::string configPath = GetConfigPath();
    const char* defaultSection = "default";
    const std::string deviceSection = BuildDeviceAttribute("device", deviceIndex);

    context.remoteIp = GetConfigString(deviceSection.c_str(), "remote_ip",
        GetConfigString(defaultSection, "remote_ip", "127.0.0.1", configPath).c_str(), configPath);
    context.platformPort = static_cast<uint16_t>(GetPrivateProfileIntA(
        deviceSection.c_str(),
        "platform_port",
        GetPrivateProfileIntA(defaultSection, "platform_port", 5501, configPath.c_str()),
        configPath.c_str()));
    context.playerPort = static_cast<uint16_t>(GetPrivateProfileIntA(
        deviceSection.c_str(),
        "player_port",
        GetPrivateProfileIntA(defaultSection, "player_port", 18888, configPath.c_str()),
        configPath.c_str()));
    context.listenPort = static_cast<uint16_t>(GetPrivateProfileIntA(
        deviceSection.c_str(),
        "listen_port",
        GetPrivateProfileIntA(defaultSection, "listen_port", 5502 + deviceIndex, configPath.c_str()),
        configPath.c_str()));
    context.doorOpenThreshold = static_cast<short>(GetPrivateProfileIntA(
        deviceSection.c_str(),
        "door_open_threshold",
        GetPrivateProfileIntA(defaultSection, "door_open_threshold", 5, configPath.c_str()),
        configPath.c_str()));
    context.enablePlayerPort = GetPrivateProfileIntA(
        deviceSection.c_str(),
        "enable_player_port",
        GetPrivateProfileIntA(defaultSection, "enable_player_port", 1, configPath.c_str()),
        configPath.c_str()) != 0;
    context.poseLimits[Pitch] = static_cast<short>(GetPrivateProfileIntA(
        deviceSection.c_str(),
        "lim_pitch",
        GetPrivateProfileIntA(defaultSection, "lim_pitch", kDefaultAngleLimit, configPath.c_str()),
        configPath.c_str()));
    context.poseLimits[Yaw] = static_cast<short>(GetPrivateProfileIntA(
        deviceSection.c_str(),
        "lim_yaw",
        GetPrivateProfileIntA(defaultSection, "lim_yaw", kDefaultAngleLimit, configPath.c_str()),
        configPath.c_str()));
    context.poseLimits[Roll] = static_cast<short>(GetPrivateProfileIntA(
        deviceSection.c_str(),
        "lim_roll",
        GetPrivateProfileIntA(defaultSection, "lim_roll", kDefaultAngleLimit, configPath.c_str()),
        configPath.c_str()));

    BuildRemoteAddress(context.platformRemote, context.remoteIp, context.platformPort);
    BuildRemoteAddress(context.playerRemote, context.remoteIp, context.playerPort);

    context.lastDO.fill(0);
    context.diStatus.fill(0);
    context.adStatus.fill(0);
    context.doorAngles.fill(kInvalidAngle);
    for (size_t index = 0; index < kDoorCount; ++index)
    {
        context.doorAngles[index] = kInvalidAngle;
    }
    context.effectStatus.fill(0);
    context.poseStatus.fill(0);
    context.primaryDoorState = "closed";
    context.diStatus[kDiSystemReady] = 1;
    context.diStatus[kDiMotionEnabled] = 1;
    context.diStatus[kDiEffectEnabled] = 1;
    context.adStatus[kAdDoorAngle] = kInvalidAngle;

    if (!OpenReceiver(context))
    {
        g_contexts.erase(deviceIndex);
        return 0;
    }

    context.running.store(true);
    context.recvThread = std::thread(ReceiveLoop, deviceIndex);
    return 1;
}

IOUI_API int __stdcall CloseDevice(uint8 deviceIndex)
{
    std::unique_lock<std::mutex> lock(g_contextsMutex);
    auto it = g_contexts.find(deviceIndex);
    if (it == g_contexts.end())
    {
        return 1;
    }

    DeviceContext& context = it->second;
    context.running.store(false);
    if (context.recvSocket != INVALID_SOCKET)
    {
        closesocket(context.recvSocket);
        context.recvSocket = INVALID_SOCKET;
    }

    std::thread recvThread = std::move(context.recvThread);
    lock.unlock();

    if (recvThread.joinable())
    {
        recvThread.join();
    }

    lock.lock();
    g_contexts.erase(deviceIndex);
    return 1;
}

IOUI_API int __stdcall SetDeviceDO(uint8 deviceIndex, short* InDOStatus)
{
    std::lock_guard<std::mutex> contextsLock(g_contextsMutex);
    auto it = g_contexts.find(deviceIndex);
    if (it == g_contexts.end() || !InDOStatus)
    {
        return 0;
    }

    DeviceContext& context = it->second;
    std::lock_guard<std::mutex> lock(context.mutex);

    int success = 1;
    bool poseDirty = false;
    std::vector<PendingEvent> ackEvents;
    const short previousReset = context.lastDO[kChannelReset];

    for (size_t index = 0; index < kDoCount; ++index)
    {
        context.lastDO[index] = InDOStatus[index];
    }

    for (size_t index = 0; index < kEffectCount; ++index)
    {
        const short value = InDOStatus[kChannelEffectBase + index] != 0 ? 1 : 0;
        if (context.effectStatus[index] != value)
        {
            const int sendResult = SendUdpText(
                context.platformRemote,
                std::string(kEffectNames[index]) + (value ? ":on" : ":off"));

            success &= sendResult;
            if (sendResult)
            {
                context.effectStatus[index] = value;
                context.diStatus[kDiEffectBase + index] = value > 0 ? 1 : 0;

                std::ostringstream payload;
                payload << "{\"effect\":\"" << kEffectNames[index] << "\",\"state\":\"" << (value ? "on" : "off") << "\"}";
                QueueAckEvent(ackEvents, std::string("effect.") + kEffectNames[index], payload.str());
            }
        }
    }

    if (InDOStatus[kChannelReset] != 0 && previousReset == 0)
    {
        const int resetResult = SendUdpText(context.platformRemote, "reset");
        success &= resetResult;
        if (resetResult)
        {
            QueueAckEvent(ackEvents, "reset", "{}");
        }
    }

    const std::array<size_t, kPoseCount> motionChannels = {
        kChannelPitch,
        kChannelYaw,
        kChannelRoll,
    };

    for (size_t index = 0; index < kPoseCount; ++index)
    {
        const size_t sourceIndex = motionChannels[index];
        const short value = InDOStatus[sourceIndex];
        if (context.poseStatus[index] != value)
        {
            context.poseStatus[index] = value;
            poseDirty = true;
        }
    }

    if (poseDirty)
    {
        const std::string poseCommand = FormatPoseCommand(context);
        const int poseResult = SendUdpText(context.platformRemote, poseCommand);
        success &= poseResult;
        if (poseResult)
        {
            std::ostringstream payload;
            payload << "{\"pitch\":" << context.poseStatus[Pitch]
                << ",\"yaw\":" << context.poseStatus[Yaw]
                << ",\"roll\":" << context.poseStatus[Roll]
                << "}";
            QueueAckEvent(ackEvents, "motion.pose", payload.str());
        }
    }

    for (const auto& eventInfo : ackEvents)
    {
        DispatchEvent(deviceIndex, context, eventInfo.eventName, eventInfo.payloadJson);
    }

    return success;
}

IOUI_API int __stdcall GetDeviceDO(uint8 deviceIndex, short* OutDOStatus)
{
    std::lock_guard<std::mutex> contextsLock(g_contextsMutex);
    auto it = g_contexts.find(deviceIndex);
    if (it == g_contexts.end() || !OutDOStatus)
    {
        return 0;
    }

    DeviceContext& context = it->second;
    std::lock_guard<std::mutex> lock(context.mutex);
    std::copy(context.lastDO.begin(), context.lastDO.end(), OutDOStatus);
    return 1;
}

IOUI_API int __stdcall GetDeviceDI(uint8 deviceIndex, BYTE* OutDIStatus)
{
    std::lock_guard<std::mutex> contextsLock(g_contextsMutex);
    auto it = g_contexts.find(deviceIndex);
    if (it == g_contexts.end() || !OutDIStatus)
    {
        return 0;
    }

    DeviceContext& context = it->second;
    std::lock_guard<std::mutex> lock(context.mutex);
    std::copy(context.diStatus.begin(), context.diStatus.end(), OutDIStatus);
    return 1;
}

IOUI_API int __stdcall GetDeviceAD(uint8 deviceIndex, short* OutADStatus)
{
    std::lock_guard<std::mutex> contextsLock(g_contextsMutex);
    auto it = g_contexts.find(deviceIndex);
    if (it == g_contexts.end() || !OutADStatus)
    {
        return 0;
    }

    DeviceContext& context = it->second;
    std::lock_guard<std::mutex> lock(context.mutex);
    std::copy(context.adStatus.begin(), context.adStatus.end(), OutADStatus);
    return 1;
}

IOUI_API int __stdcall RefreshStreamingData(uint8 deviceIndex, BYTE* Data, unsigned int Size)
{
    if (!Data || Size < sizeof(short))
    {
        return 0;
    }

    short doBuffer[kDoCount] = { 0 };
    const size_t inputCount = std::min<size_t>(kCommonControlCount, Size / sizeof(short));
    std::memcpy(doBuffer, Data, inputCount * sizeof(short));
    for (size_t index = inputCount; index < kCommonControlCount; ++index)
    {
        doBuffer[index] = 0;
    }
    return SetDeviceDO(deviceIndex, doBuffer);
}

IOUI_API int __stdcall WritePluginChannel(uint8 deviceIndex, const char* channelName, const BYTE* data, unsigned int size)
{
    if (!channelName)
    {
        return 0;
    }

    std::lock_guard<std::mutex> contextsLock(g_contextsMutex);
    auto it = g_contexts.find(deviceIndex);
    if (it == g_contexts.end())
    {
        return 0;
    }

    DeviceContext& context = it->second;

    if (std::strcmp(channelName, kChannelCapabilities) == 0)
    {
        return context.channelBinding.DispatchText(deviceIndex, kChannelCapabilities, BuildCapabilitiesJson(context));
    }

    if (std::strcmp(channelName, kChannelRpcReq) == 0)
    {
        const std::string request = ioui::BytesToString(data, size);
        const std::string requestId = ExtractJsonStringField(request, "requestId");
        const std::string topic = ExtractJsonStringField(request, "topic");

        if (topic == "plugin.capabilities" || topic == "motion.capabilities" || topic == "fxk.capabilities")
        {
            return context.channelBinding.DispatchRpcResponseJson(deviceIndex, requestId, true, BuildCapabilitiesJson(context));
        }

        if (!requestId.empty())
        {
            return context.channelBinding.DispatchRpcResponseJson(deviceIndex, requestId, false, std::string(), "unsupported_topic", "unsupported fxk rpc topic");
        }

        return 0;
    }

    if (!data || size == 0)
    {
        return 0;
    }

    const std::string payload = ioui::BytesToString(data, size);

    if (std::strcmp(channelName, kChannelOut) == 0)
    {
        return SendUdpText(context.platformRemote, payload);
    }

    if (std::strcmp(channelName, kChannelPlayerOut) == 0)
    {
        if (!context.enablePlayerPort)
        {
            return 0;
        }
        return SendUdpText(context.playerRemote, payload);
    }

    return 0;
}

IOUI_API int __stdcall SetPluginChannelDispatcher(uint8 deviceIndex, PluginChannelDispatcher dispatcher, void* userData)
{
    std::lock_guard<std::mutex> contextsLock(g_contextsMutex);
    auto it = g_contexts.find(deviceIndex);
    if (it == g_contexts.end())
    {
        return 0;
    }

    DeviceContext& context = it->second;
    std::lock_guard<std::mutex> lock(context.mutex);
    return context.channelBinding.SetDispatcher(dispatcher, userData);
}