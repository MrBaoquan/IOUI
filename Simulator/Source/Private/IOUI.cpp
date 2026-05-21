/** Copyright (c) 2018 Hefei And Technology Co.,Ltd
 *  Author: MrBaoquan
 *  CreateTime: 2018-5-16 10:44
 *  Email: mrma617@gmail.com
 */

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <winsock2.h>
#include <ws2tcpip.h>
#include <wincrypt.h>
#include <windows.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <functional>
#include <map>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#pragma comment(lib, "Ws2_32.lib")
#pragma comment(lib, "Advapi32.lib")

#include "IOUI.h"
#include "IOUIChannelHelper.hpp"
#include "Paths.hpp"

namespace dh = DevelopHelper;

namespace
{
    constexpr size_t kDoCount = 256;
    constexpr size_t kDiCount = 256;
    constexpr size_t kAdCount = 256;
    constexpr size_t kLegacyIoCount = 255;
    constexpr size_t kEffectCount = 7;
    constexpr size_t kChannelDuration = 0;
    constexpr size_t kChannelPitch = 1;
    constexpr size_t kChannelYaw = 2;
    constexpr size_t kChannelRoll = 3;
    constexpr size_t kChannelReset = 9;
    constexpr size_t kChannelEffectBase = 16;
    constexpr size_t kChannelSeatBeltLock = 32;
    constexpr size_t kChannelLapBarDown = 33;
    constexpr size_t kChannelLapBarUp = 34;
    constexpr size_t kChannelDoorOpen = 35;
    constexpr size_t kChannelDoorClose = 36;
    constexpr size_t kChannelCarrierToPresentation = 44;
    constexpr size_t kChannelCarrierToParked = 45;
    constexpr size_t kChannelCarrierHold = 46;
    constexpr size_t kDiSystemReady = 0;
    constexpr size_t kDiMotionEnabled = 1;
    constexpr size_t kDiEffectEnabled = 2;
    constexpr size_t kDiEffectBase = 16;
    constexpr size_t kDiSeatBeltLocked = 32;
    constexpr size_t kDiLapBarDownDone = 33;
    constexpr size_t kDiLapBarUpDone = 34;
    constexpr size_t kDiDoorOpened = 35;
    constexpr size_t kDiDoorClosed = 36;
    constexpr size_t kDiDoorOpening = 37;
    constexpr size_t kDiDoorClosing = 38;
    constexpr size_t kDiMechMoving = 39;
    constexpr size_t kDiInterlockOk = 46;
    constexpr size_t kDiCarrierAtPresentation = 48;
    constexpr size_t kDiCarrierAtParked = 49;
    constexpr size_t kDiCarrierMovingToPresentation = 50;
    constexpr size_t kDiCarrierMovingToParked = 51;
    constexpr size_t kDiCarrierHolding = 52;
    constexpr size_t kAdDoorPositionPercent = 16;
    constexpr size_t kAdDoorAngle = 17;
    constexpr size_t kAdLapBarPositionPercent = 18;
    constexpr size_t kAdCarrierPositionPercent = 22;
    constexpr short kDoorFullyOpenAngle = 270;

    const std::array<const char*, kEffectCount> kEffectNames = {
        "water", "snow", "wind", "fog", "hot", "light", "vibrate"
    };

    DeviceInfo g_deviceInfo;

    enum class DoorCommand
    {
        None,
        Open,
        Close,
    };

    enum class LapBarCommand
    {
        None,
        Down,
        Up,
    };

    enum class CarrierCommand
    {
        None,
        ToPresentation,
        ToParked,
        Hold,
    };

    struct SimulatorConfig
    {
        int tickMs = 50;
        int doorDurationMs = 3000;
        int lapBarDurationMs = 3000;
        int carrierDurationMs = 3000;
        bool embeddedUiEnabled = false;
        bool webEnabled = false;
        int webPort = 18080;
        std::string webAutoOpen = "resume";
    };

    struct PendingEvent
    {
        std::string name;
        std::string payloadJson;
    };

    struct DeviceContext
    {
        std::array<short, kDoCount> doStatus{};
        std::array<BYTE, kDiCount> diStatus{};
        std::array<short, kAdCount> adStatus{};
        std::array<short, kEffectCount> effectStatus{};
        ioui::PluginChannelBinding channelBinding;
        SimulatorConfig config;
        std::thread worker;
        std::atomic<bool> running{ false };
        std::mutex mutex;
        bool doorMoving = false;
        bool doorOpened = false;
        int doorStartPercent = 0;
        int doorTargetPercent = 0;
        long long doorStartedMs = 0;
        bool lapBarMoving = false;
        bool lapBarLocked = false;
        int lapBarStartPercent = 0;
        int lapBarTargetPercent = 0;
        long long lapBarStartedMs = 0;
        bool carrierMoving = false;
        bool carrierHolding = false;
        int carrierStartPercent = 0;
        int carrierTargetPercent = 0;
        long long carrierStartedMs = 0;
        long long lastTickMs = 0;
    };

    std::map<uint8, DeviceContext> g_contexts;
    std::mutex g_contextsMutex;

    struct WebServerState
    {
        std::thread worker;
        std::atomic<bool> running{ false };
        SOCKET listenSocket = INVALID_SOCKET;
        int port = 0;
    };

    WebServerState g_webServer;
    std::mutex g_webServerMutex;

    void ResetStateLocked(DeviceContext& context);
    void ApplyDoorCommandLocked(DeviceContext& context, DoorCommand command);
    void ApplyLapBarCommandLocked(DeviceContext& context, LapBarCommand command);
    void ApplyCarrierCommandLocked(DeviceContext& context, CarrierCommand command);
    std::vector<PendingEvent> ApplyDoStatusLocked(DeviceContext& context, const short* inputStatus, size_t inputCount = kDoCount);
    void DispatchEvents(uint8 deviceIndex, const ioui::PluginChannelBinding& binding, const std::vector<PendingEvent>& events);
    int WithContext(uint8 deviceIndex, const std::function<int(DeviceContext&)>& action);

    std::string GetConfigPath()
    {
        return dh::Paths::Instance().GetModuleDir() + "Config\\Simulator\\config.ini";
    }

    std::string GetWebRootPath()
    {
        return dh::Paths::Instance().GetModuleDir() + "Config\\Simulator\\web\\";
    }

    std::string BuildSseHeaders()
    {
        return std::string("HTTP/1.1 200 OK\r\n")
            + "Content-Type: text/event-stream\r\n"
            + "Cache-Control: no-cache\r\n"
            + "Connection: keep-alive\r\n"
            + "Access-Control-Allow-Origin: *\r\n"
            + "X-Accel-Buffering: no\r\n\r\n";
    }

    std::string BuildSseEvent(const char* eventName, const std::string& data)
    {
        std::ostringstream stream;
        if (eventName && eventName[0] != '\0')
        {
            stream << "event: " << eventName << "\n";
        }
        stream << "data: " << data << "\n\n";
        return stream.str();
    }

    std::string Base64Encode(const BYTE* data, DWORD size)
    {
        static const char* table = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        std::string encoded;
        encoded.reserve(((size + 2) / 3) * 4);
        for (DWORD offset = 0; offset < size; offset += 3)
        {
            const DWORD remaining = size - offset;
            const BYTE a = data[offset];
            const BYTE b = remaining > 1 ? data[offset + 1] : 0;
            const BYTE c = remaining > 2 ? data[offset + 2] : 0;
            encoded.push_back(table[(a >> 2) & 0x3F]);
            encoded.push_back(table[((a & 0x03) << 4) | ((b >> 4) & 0x0F)]);
            encoded.push_back(remaining > 1 ? table[((b & 0x0F) << 2) | ((c >> 6) & 0x03)] : '=');
            encoded.push_back(remaining > 2 ? table[c & 0x3F] : '=');
        }
        return encoded;
    }

    std::string TrimHttpHeaderValue(const std::string& value)
    {
        size_t start = 0;
        while (start < value.size() && std::isspace(static_cast<unsigned char>(value[start])) != 0)
        {
            ++start;
        }
        size_t end = value.size();
        while (end > start && std::isspace(static_cast<unsigned char>(value[end - 1])) != 0)
        {
            --end;
        }
        return value.substr(start, end - start);
    }

    std::string ExtractHttpHeader(const std::string& request, const char* headerName)
    {
        std::istringstream stream(request);
        std::string line;
        const std::string wanted = std::string(headerName) + ":";
        while (std::getline(stream, line))
        {
            if (!line.empty() && line.back() == '\r')
            {
                line.pop_back();
            }
            if (line.size() >= wanted.size()
                && _strnicmp(line.c_str(), wanted.c_str(), wanted.size()) == 0)
            {
                return TrimHttpHeaderValue(line.substr(wanted.size()));
            }
        }
        return std::string();
    }

    std::string BuildWebSocketAcceptKey(const std::string& clientKey)
    {
        const std::string source = clientKey + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
        HCRYPTPROV provider = 0;
        HCRYPTHASH hash = 0;
        BYTE digest[20] = { 0 };
        DWORD digestSize = static_cast<DWORD>(sizeof(digest));
        if (!CryptAcquireContextA(&provider, nullptr, nullptr, PROV_RSA_FULL, CRYPT_VERIFYCONTEXT))
        {
            return std::string();
        }
        if (!CryptCreateHash(provider, CALG_SHA1, 0, 0, &hash))
        {
            CryptReleaseContext(provider, 0);
            return std::string();
        }
        const BOOL ok = CryptHashData(hash, reinterpret_cast<const BYTE*>(source.data()), static_cast<DWORD>(source.size()), 0)
            && CryptGetHashParam(hash, HP_HASHVAL, digest, &digestSize, 0);
        CryptDestroyHash(hash);
        CryptReleaseContext(provider, 0);
        return ok ? Base64Encode(digest, digestSize) : std::string();
    }

    std::string BuildWebSocketHandshakeResponse(const std::string& acceptKey)
    {
        return std::string("HTTP/1.1 101 Switching Protocols\r\n")
            + "Upgrade: websocket\r\n"
            + "Connection: Upgrade\r\n"
            + "Sec-WebSocket-Accept: " + acceptKey + "\r\n\r\n";
    }

    int ReadConfigInt(const char* section, const char* key, int defaultValue, const std::string& configPath)
    {
        return GetPrivateProfileIntA(section, key, defaultValue, configPath.c_str());
    }

    bool ReadConfigBool(const char* section, const char* key, bool defaultValue, const std::string& configPath)
    {
        return ReadConfigInt(section, key, defaultValue ? 1 : 0, configPath) != 0;
    }

    std::string ReadConfigString(const char* section, const char* key, const char* defaultValue, const std::string& configPath)
    {
        char value[MAX_PATH] = { 0 };
        GetPrivateProfileStringA(section, key, defaultValue, value, MAX_PATH, configPath.c_str());
        return value;
    }

    SimulatorConfig LoadConfig(uint8 deviceIndex)
    {
        const std::string configPath = GetConfigPath();
        const std::string deviceSection = "device_" + std::to_string(static_cast<int>(deviceIndex));

        SimulatorConfig config;
        config.tickMs = std::max(10, ReadConfigInt(deviceSection.c_str(), "tick_ms", ReadConfigInt("default", "tick_ms", config.tickMs, configPath), configPath));
        config.doorDurationMs = std::max(1, ReadConfigInt(deviceSection.c_str(), "door_duration_ms", ReadConfigInt("default", "door_duration_ms", config.doorDurationMs, configPath), configPath));
        config.lapBarDurationMs = std::max(1, ReadConfigInt(deviceSection.c_str(), "lap_bar_duration_ms", ReadConfigInt("default", "lap_bar_duration_ms", config.lapBarDurationMs, configPath), configPath));
        config.carrierDurationMs = std::max(1, ReadConfigInt(deviceSection.c_str(), "carrier_duration_ms", ReadConfigInt("default", "carrier_duration_ms", config.carrierDurationMs, configPath), configPath));
        config.embeddedUiEnabled = ReadConfigBool(deviceSection.c_str(), "embedded_ui", ReadConfigBool("default", "embedded_ui", config.embeddedUiEnabled, configPath), configPath);
        config.webEnabled = ReadConfigBool(deviceSection.c_str(), "web_enabled", ReadConfigBool("default", "web_enabled", config.webEnabled, configPath), configPath);
        config.webPort = ReadConfigInt(deviceSection.c_str(), "web_port", ReadConfigInt("default", "web_port", config.webPort, configPath), configPath);
        config.webAutoOpen = ReadConfigString(deviceSection.c_str(), "web_auto_open", ReadConfigString("default", "web_auto_open", config.webAutoOpen.c_str(), configPath).c_str(), configPath);
        return config;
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

    bool ExtractJsonIntField(const std::string& json, const char* fieldName, int& value)
    {
        if (!fieldName)
        {
            return false;
        }

        const std::string token = std::string("\"") + fieldName + "\"";
        const auto fieldPos = json.find(token);
        if (fieldPos == std::string::npos)
        {
            return false;
        }

        const auto colonPos = json.find(':', fieldPos + token.size());
        if (colonPos == std::string::npos)
        {
            return false;
        }

        auto valueStart = colonPos + 1;
        while (valueStart < json.size() && std::isspace(static_cast<unsigned char>(json[valueStart])) != 0)
        {
            ++valueStart;
        }

        char* endPtr = nullptr;
        const long parsed = std::strtol(json.c_str() + valueStart, &endPtr, 10);
        if (endPtr == json.c_str() + valueStart)
        {
            return false;
        }

        value = static_cast<int>(parsed);
        return true;
    }

    long long NowSteadyMs()
    {
        using namespace std::chrono;
        return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
    }

    short ClampPercent(int value)
    {
        return static_cast<short>(std::max(0, std::min(100, value)));
    }

    short AngleFromPercent(int percent)
    {
        return static_cast<short>((std::max(0, std::min(100, percent)) * kDoorFullyOpenAngle) / 100);
    }

    void UpdateMechanismStatusLocked(DeviceContext& context)
    {
        const bool mechMoving = context.doorMoving || context.lapBarMoving || context.carrierMoving;
        context.diStatus[7] = mechMoving ? 1 : 0;
        context.diStatus[kDiMechMoving] = mechMoving ? 1 : 0;
        context.diStatus[kDiInterlockOk] = context.diStatus[kDiSeatBeltLocked] != 0 ? 1 : 0;
    }

    void SetDoorFeedbackLocked(DeviceContext& context, int percent, bool moving, int targetPercent)
    {
        const short clampedPercent = ClampPercent(percent);
        context.adStatus[kAdDoorPositionPercent] = clampedPercent;
        context.adStatus[kAdDoorAngle] = AngleFromPercent(clampedPercent);
        context.diStatus[kDiDoorOpened] = clampedPercent >= 100 ? 1 : 0;
        context.diStatus[kDiDoorClosed] = clampedPercent <= 0 ? 1 : 0;
        context.diStatus[kDiDoorOpening] = moving && targetPercent > percent ? 1 : 0;
        context.diStatus[kDiDoorClosing] = moving && targetPercent < percent ? 1 : 0;
        UpdateMechanismStatusLocked(context);
    }

    void SetLapBarFeedbackLocked(DeviceContext& context, int percent, bool moving, int targetPercent)
    {
        const short clampedPercent = ClampPercent(percent);
        context.adStatus[kAdLapBarPositionPercent] = clampedPercent;
        context.diStatus[kDiSeatBeltLocked] = clampedPercent >= 100 ? 1 : 0;
        context.diStatus[kDiLapBarDownDone] = clampedPercent >= 100 ? 1 : 0;
        context.diStatus[kDiLapBarUpDone] = clampedPercent <= 0 ? 1 : 0;
        context.lapBarLocked = clampedPercent >= 100;
        if (moving)
        {
            context.diStatus[kDiLapBarDownDone] = 0;
            context.diStatus[kDiLapBarUpDone] = 0;
        }
        UpdateMechanismStatusLocked(context);
    }

    void SetCarrierFeedbackLocked(DeviceContext& context, int percent, bool moving, int targetPercent, bool holding)
    {
        const short clampedPercent = ClampPercent(percent);
        context.adStatus[kAdCarrierPositionPercent] = clampedPercent;
        context.diStatus[kDiCarrierAtPresentation] = clampedPercent >= 100 ? 1 : 0;
        context.diStatus[kDiCarrierAtParked] = clampedPercent <= 0 ? 1 : 0;
        context.diStatus[kDiCarrierMovingToPresentation] = moving && targetPercent > percent ? 1 : 0;
        context.diStatus[kDiCarrierMovingToParked] = moving && targetPercent < percent ? 1 : 0;
        context.diStatus[kDiCarrierHolding] = holding ? 1 : 0;
        UpdateMechanismStatusLocked(context);
    }

    std::string BuildDoorPayloadJson(const DeviceContext& context)
    {
        std::ostringstream payload;
        payload << "{\"position_percent\":" << context.adStatus[kAdDoorPositionPercent]
            << ",\"angle\":" << context.adStatus[kAdDoorAngle]
            << ",\"opened\":" << (context.diStatus[kDiDoorOpened] ? "true" : "false")
            << ",\"closed\":" << (context.diStatus[kDiDoorClosed] ? "true" : "false")
            << ",\"opening\":" << (context.diStatus[kDiDoorOpening] ? "true" : "false")
            << ",\"closing\":" << (context.diStatus[kDiDoorClosing] ? "true" : "false")
            << "}";
        return payload.str();
    }

    std::string BuildLapBarPayloadJson(const DeviceContext& context)
    {
        std::ostringstream payload;
        payload << "{\"position_percent\":" << context.adStatus[kAdLapBarPositionPercent]
            << ",\"locked\":" << (context.diStatus[kDiSeatBeltLocked] ? "true" : "false")
            << ",\"down_done\":" << (context.diStatus[kDiLapBarDownDone] ? "true" : "false")
            << ",\"up_done\":" << (context.diStatus[kDiLapBarUpDone] ? "true" : "false")
            << ",\"moving\":" << (context.lapBarMoving ? "true" : "false")
            << "}";
        return payload.str();
    }

    std::string BuildCarrierPayloadJson(const DeviceContext& context)
    {
        std::ostringstream payload;
        payload << "{\"position_percent\":" << context.adStatus[kAdCarrierPositionPercent]
            << ",\"at_presentation\":" << (context.diStatus[kDiCarrierAtPresentation] ? "true" : "false")
            << ",\"at_parked\":" << (context.diStatus[kDiCarrierAtParked] ? "true" : "false")
            << ",\"moving_to_presentation\":" << (context.diStatus[kDiCarrierMovingToPresentation] ? "true" : "false")
            << ",\"moving_to_parked\":" << (context.diStatus[kDiCarrierMovingToParked] ? "true" : "false")
            << ",\"holding\":" << (context.diStatus[kDiCarrierHolding] ? "true" : "false")
            << "}";
        return payload.str();
    }

    std::string BuildShortArrayJson(const short* values, size_t count)
    {
        std::ostringstream arrayJson;
        arrayJson << "[";
        for (size_t index = 0; index < count; ++index)
        {
            if (index > 0)
            {
                arrayJson << ",";
            }
            arrayJson << values[index];
        }
        arrayJson << "]";
        return arrayJson.str();
    }

    std::string BuildByteArrayJson(const BYTE* values, size_t count)
    {
        std::ostringstream arrayJson;
        arrayJson << "[";
        for (size_t index = 0; index < count; ++index)
        {
            if (index > 0)
            {
                arrayJson << ",";
            }
            arrayJson << static_cast<int>(values[index]);
        }
        arrayJson << "]";
        return arrayJson.str();
    }

    std::string BuildIoSnapshotJson(const DeviceContext& context)
    {
        std::ostringstream snapshot;
        snapshot << "{\"counts\":{\"do\":" << kDoCount
            << ",\"di\":" << kDiCount
            << ",\"ad\":" << kAdCount
            << "},\"do\":" << BuildShortArrayJson(context.doStatus.data(), context.doStatus.size())
            << ",\"di\":" << BuildByteArrayJson(context.diStatus.data(), context.diStatus.size())
            << ",\"ad\":" << BuildShortArrayJson(context.adStatus.data(), context.adStatus.size())
            << "}";
        return snapshot.str();
    }

    std::string BuildSnapshotJson(const DeviceContext& context)
    {
        std::ostringstream snapshot;
        snapshot << "{\"plugin_name\":\"Simulator\",\"preset\":\"motion\",\"io\":" << BuildIoSnapshotJson(context) << ",\"door\":" << BuildDoorPayloadJson(context) << ",\"lap_bar\":" << BuildLapBarPayloadJson(context) << ",\"carrier\":" << BuildCarrierPayloadJson(context) << ",\"effects\":{"
            << "\"water\":" << context.effectStatus[0]
            << ",\"snow\":" << context.effectStatus[1]
            << ",\"wind\":" << context.effectStatus[2]
            << ",\"fog\":" << context.effectStatus[3]
            << ",\"hot\":" << context.effectStatus[4]
            << ",\"light\":" << context.effectStatus[5]
            << ",\"vibrate\":" << context.effectStatus[6]
            << "},\"ui\":{\"embedded_enabled\":" << (context.config.embeddedUiEnabled ? "true" : "false")
            << ",\"web_enabled\":" << (context.config.webEnabled ? "true" : "false")
            << ",\"web_port\":" << context.config.webPort
            << ",\"web_auto_open\":\"" << ioui::EscapeJsonString(context.config.webAutoOpen) << "\"}}";
        return snapshot.str();
    }

    std::string BuildInstancesJson()
    {
        std::ostringstream response;
        response << "{\"instances\":[";
        bool first = true;
        std::lock_guard<std::mutex> contextsLock(g_contextsMutex);
        for (auto& contextPair : g_contexts)
        {
            std::lock_guard<std::mutex> lock(contextPair.second.mutex);
            if (!first)
            {
                response << ",";
            }
            first = false;
            response << "{\"device_index\":" << static_cast<int>(contextPair.first)
                << ",\"snapshot\":" << BuildSnapshotJson(contextPair.second) << "}";
        }
        response << "]}";
        return response.str();
    }

    std::string BuildCapabilitiesJson(const DeviceContext& context)
    {
        std::ostringstream capabilities;
        capabilities << "{"
            << "\"plugin_name\":\"Simulator\"," 
            << "\"protocol_version\":\"simulator-core-v1,motion-channel-v1\"," 
            << "\"preset\":\"motion\"," 
            << "\"supports_generic_io\":true," 
            << "\"io_counts\":{\"do\":" << kDoCount << ",\"di\":" << kDiCount << ",\"ad\":" << kAdCount << "},"
            << "\"supports_io_snapshot\":true,"
            << "\"supports_io_write\":[\"do\",\"di\",\"ad\"],"
            << "\"supports_core_motion\":true," 
            << "\"supports_motion_axes\":[\"pitch\",\"yaw\",\"roll\"]," 
            << "\"supports_common_controls\":[\"reset\"]," 
            << "\"supports_effect_channels\":[\"water\",\"snow\",\"wind\",\"fog\",\"hot\",\"light\",\"vibrate\"]," 
            << "\"supports_mech_channels\":[\"seat_belt.lock\",\"lap_bar.down\",\"lap_bar.up\",\"door.open\",\"door.close\",\"carrier.to_presentation\",\"carrier.to_parked\",\"carrier.hold\"]," 
            << "\"supports_di_channels\":[\"system_ready\",\"motion_enabled\",\"effect_enabled\",\"seat_belt_locked\",\"lap_bar_down_done\",\"lap_bar_up_done\",\"door_opened\",\"door_closed\",\"door_opening\",\"door_closing\",\"mech_moving\",\"interlock_ok\",\"carrier_at_presentation\",\"carrier_at_parked\",\"carrier_moving_to_presentation\",\"carrier_moving_to_parked\",\"carrier_holding\"]," 
            << "\"supports_ad_channels\":[\"door_position_percent\",\"door_angle\",\"lap_bar_position_percent\",\"carrier_position_percent\"]," 
            << "\"supports_event_feedback\":true," 
            << "\"supports_rpc\":true," 
            << "\"ui\":{\"embedded_enabled\":" << (context.config.embeddedUiEnabled ? "true" : "false")
            << ",\"web_enabled\":" << (context.config.webEnabled ? "true" : "false")
            << ",\"web_port\":" << context.config.webPort
            << ",\"web_endpoint\":\"http://127.0.0.1:" << context.config.webPort << "/\""
            << ",\"web_auto_open\":\"" << ioui::EscapeJsonString(context.config.webAutoOpen) << "\"},"
            << "\"channels\":["
            << "{\"name\":\"simulator.command\",\"direction\":\"host_to_plugin\",\"contentType\":\"text/plain\",\"mode\":\"command\"},"
            << "{\"name\":\"simulator.snapshot\",\"direction\":\"plugin_to_host\",\"contentType\":\"application/json\",\"mode\":\"message\"},"
            << "{\"name\":\"simulator.io.snapshot\",\"direction\":\"plugin_to_host\",\"contentType\":\"application/json\",\"mode\":\"message\"},"
            << "{\"name\":\"_event\",\"direction\":\"plugin_to_host\",\"contentType\":\"application/json\",\"mode\":\"event\"},"
            << "{\"name\":\"_capabilities\",\"direction\":\"bidirectional\",\"contentType\":\"application/json\",\"mode\":\"request\"},"
            << "{\"name\":\"_rpc.req\",\"direction\":\"host_to_plugin\",\"contentType\":\"application/json\",\"mode\":\"request\"},"
            << "{\"name\":\"_rpc.res\",\"direction\":\"plugin_to_host\",\"contentType\":\"application/json\",\"mode\":\"response\"}"
            << "]}";
        return capabilities.str();
    }

    std::string ReadTextFile(const std::string& filePath)
    {
        std::ifstream file(filePath, std::ios::binary);
        if (!file)
        {
            return std::string();
        }

        std::ostringstream contents;
        contents << file.rdbuf();
        return contents.str();
    }

    std::string NormalizeStaticPath(const std::string& requestPath)
    {
        std::string relativePath = requestPath == "/" ? "index.html" : requestPath.substr(1);
        std::replace(relativePath.begin(), relativePath.end(), '/', '\\');
        if (relativePath.find("..") != std::string::npos || relativePath.find(':') != std::string::npos)
        {
            return std::string();
        }
        return relativePath;
    }

    std::string ContentTypeForPath(const std::string& path)
    {
        const auto dot = path.find_last_of('.');
        const std::string ext = dot == std::string::npos ? std::string() : path.substr(dot + 1);
        if (ext == "html") return "text/html; charset=utf-8";
        if (ext == "css") return "text/css; charset=utf-8";
        if (ext == "js") return "application/javascript; charset=utf-8";
        if (ext == "json") return "application/json; charset=utf-8";
        return "text/plain; charset=utf-8";
    }

    std::string BuildHttpResponse(int statusCode, const std::string& statusText, const std::string& contentType, const std::string& body)
    {
        std::ostringstream response;
        response << "HTTP/1.1 " << statusCode << " " << statusText << "\r\n"
            << "Content-Type: " << contentType << "\r\n"
            << "Content-Length: " << body.size() << "\r\n"
            << "Access-Control-Allow-Origin: *\r\n"
            << "Access-Control-Allow-Methods: GET, POST, OPTIONS\r\n"
            << "Access-Control-Allow-Headers: Content-Type\r\n"
            << "Connection: close\r\n\r\n"
            << body;
        return response.str();
    }

    bool ParseDeviceIndexSegment(const std::string& path, size_t prefixLength, uint8& deviceIndex, std::string& remainder)
    {
        const size_t nextSlash = path.find('/', prefixLength);
        const std::string indexText = nextSlash == std::string::npos ? path.substr(prefixLength) : path.substr(prefixLength, nextSlash - prefixLength);
        if (indexText.empty() || !std::all_of(indexText.begin(), indexText.end(), [](unsigned char ch) { return std::isdigit(ch) != 0; }))
        {
            return false;
        }

        const int parsed = std::atoi(indexText.c_str());
        if (parsed < 0 || parsed > 255)
        {
            return false;
        }

        deviceIndex = static_cast<uint8>(parsed);
        remainder = nextSlash == std::string::npos ? std::string() : path.substr(nextSlash + 1);
        return true;
    }

    bool ParseIoWritePath(const std::string& remainder, std::string& kind, size_t& channelIndex, int& value)
    {
        const std::string prefix = "io/";
        if (remainder.rfind(prefix, 0) != 0)
        {
            return false;
        }

        const size_t kindStart = prefix.size();
        const size_t firstSlash = remainder.find('/', kindStart);
        const size_t secondSlash = firstSlash == std::string::npos ? std::string::npos : remainder.find('/', firstSlash + 1);
        if (firstSlash == std::string::npos || secondSlash == std::string::npos)
        {
            return false;
        }

        kind = remainder.substr(kindStart, firstSlash - kindStart);
        const std::string channelText = remainder.substr(firstSlash + 1, secondSlash - firstSlash - 1);
        const std::string valueText = remainder.substr(secondSlash + 1);
        if (channelText.empty() || valueText.empty())
        {
            return false;
        }

        char* channelEnd = nullptr;
        char* valueEnd = nullptr;
        const long parsedChannel = std::strtol(channelText.c_str(), &channelEnd, 10);
        const long parsedValue = std::strtol(valueText.c_str(), &valueEnd, 10);
        if (*channelEnd != '\0' || *valueEnd != '\0' || parsedChannel < 0)
        {
            return false;
        }

        channelIndex = static_cast<size_t>(parsedChannel);
        value = static_cast<int>(parsedValue);
        return true;
    }

    bool IsValidIoChannel(const std::string& kind, size_t channelIndex)
    {
        if (kind == "do") return channelIndex < kDoCount;
        if (kind == "di") return channelIndex < kDiCount;
        if (kind == "ad") return channelIndex < kAdCount;
        return false;
    }

    std::vector<PendingEvent> SetIoValueLocked(DeviceContext& context, const std::string& kind, size_t channelIndex, int value)
    {
        std::vector<PendingEvent> events;
        if (!IsValidIoChannel(kind, channelIndex))
        {
            return events;
        }

        if (kind == "do")
        {
            std::array<short, kDoCount> nextStatus = context.doStatus;
            nextStatus[channelIndex] = static_cast<short>(value);
            events = ApplyDoStatusLocked(context, nextStatus.data());
        }
        else if (kind == "di")
        {
            context.diStatus[channelIndex] = static_cast<BYTE>(std::max(0, std::min(255, value)));
        }
        else if (kind == "ad")
        {
            context.adStatus[channelIndex] = static_cast<short>(value);
        }

        std::ostringstream payload;
        payload << "{\"kind\":\"" << kind << "\",\"channel\":" << channelIndex << ",\"value\":" << value << "}";
        events.push_back({ "simulator.io.changed", payload.str() });
        return events;
    }

    std::string HandleApiRequest(const std::string& method, const std::string& path)
    {
        if (method == "OPTIONS")
        {
            return BuildHttpResponse(204, "No Content", "text/plain; charset=utf-8", std::string());
        }

        if (method == "GET" && path == "/api/instances")
        {
            return BuildHttpResponse(200, "OK", "application/json; charset=utf-8", BuildInstancesJson());
        }

        const std::string prefix = "/api/instances/";
        if (path.rfind(prefix, 0) != 0)
        {
            return BuildHttpResponse(404, "Not Found", "application/json; charset=utf-8", "{\"error\":\"not_found\"}");
        }

        uint8 deviceIndex = 0;
        std::string remainder;
        if (!ParseDeviceIndexSegment(path, prefix.size(), deviceIndex, remainder))
        {
            return BuildHttpResponse(400, "Bad Request", "application/json; charset=utf-8", "{\"error\":\"invalid_device_index\"}");
        }

        if (method == "GET" && remainder == "snapshot")
        {
            std::string body;
            const int result = WithContext(deviceIndex, [&body](DeviceContext& context) -> int {
                std::lock_guard<std::mutex> lock(context.mutex);
                body = BuildSnapshotJson(context);
                return 1;
            });
            return result ? BuildHttpResponse(200, "OK", "application/json; charset=utf-8", body)
                : BuildHttpResponse(404, "Not Found", "application/json; charset=utf-8", "{\"error\":\"device_not_found\"}");
        }

        if (method == "GET" && remainder == "io")
        {
            std::string body;
            const int result = WithContext(deviceIndex, [&body](DeviceContext& context) -> int {
                std::lock_guard<std::mutex> lock(context.mutex);
                body = BuildIoSnapshotJson(context);
                return 1;
            });
            return result ? BuildHttpResponse(200, "OK", "application/json; charset=utf-8", body)
                : BuildHttpResponse(404, "Not Found", "application/json; charset=utf-8", "{\"error\":\"device_not_found\"}");
        }

        if (method == "GET" && remainder == "capabilities")
        {
            std::string body;
            const int result = WithContext(deviceIndex, [&body](DeviceContext& context) -> int {
                std::lock_guard<std::mutex> lock(context.mutex);
                body = BuildCapabilitiesJson(context);
                return 1;
            });
            return result ? BuildHttpResponse(200, "OK", "application/json; charset=utf-8", body)
                : BuildHttpResponse(404, "Not Found", "application/json; charset=utf-8", "{\"error\":\"device_not_found\"}");
        }

        if (method == "POST" && (remainder == "commands/open" || remainder == "commands/close" || remainder == "commands/reset" || remainder == "commands/lapbar-down" || remainder == "commands/lapbar-up" || remainder == "commands/carrier-presentation" || remainder == "commands/carrier-parked" || remainder == "commands/carrier-hold"))
        {
            const int result = WithContext(deviceIndex, [deviceIndex, &remainder](DeviceContext& context) -> int {
                if (remainder == "commands/reset")
                {
                    {
                        std::lock_guard<std::mutex> lock(context.mutex);
                        ResetStateLocked(context);
                    }
                    return context.channelBinding.DispatchEventJson(deviceIndex, "simulator.reset", "{\"source\":\"web\"}") || 1;
                }

                if (remainder == "commands/lapbar-down" || remainder == "commands/lapbar-up")
                {
                    const bool down = remainder == "commands/lapbar-down";
                    {
                        std::lock_guard<std::mutex> lock(context.mutex);
                        ApplyLapBarCommandLocked(context, down ? LapBarCommand::Down : LapBarCommand::Up);
                    }
                    return context.channelBinding.DispatchEventJson(deviceIndex, "motion.lap_bar.command", down ? "{\"command\":\"down\",\"source\":\"web\"}" : "{\"command\":\"up\",\"source\":\"web\"}") || 1;
                }

                if (remainder == "commands/carrier-presentation" || remainder == "commands/carrier-parked" || remainder == "commands/carrier-hold")
                {
                    const CarrierCommand command = remainder == "commands/carrier-presentation"
                        ? CarrierCommand::ToPresentation
                        : (remainder == "commands/carrier-parked" ? CarrierCommand::ToParked : CarrierCommand::Hold);
                    const char* payload = remainder == "commands/carrier-presentation"
                        ? "{\"command\":\"to_presentation\",\"source\":\"web\"}"
                        : (remainder == "commands/carrier-parked" ? "{\"command\":\"to_parked\",\"source\":\"web\"}" : "{\"command\":\"hold\",\"source\":\"web\"}");
                    {
                        std::lock_guard<std::mutex> lock(context.mutex);
                        ApplyCarrierCommandLocked(context, command);
                    }
                    return context.channelBinding.DispatchEventJson(deviceIndex, "carrier.position.command", payload) || 1;
                }

                const bool open = remainder == "commands/open";
                {
                    std::lock_guard<std::mutex> lock(context.mutex);
                    ApplyDoorCommandLocked(context, open ? DoorCommand::Open : DoorCommand::Close);
                }
                return context.channelBinding.DispatchEventJson(deviceIndex, "motion.door.command", open ? "{\"command\":\"open\",\"source\":\"web\"}" : "{\"command\":\"close\",\"source\":\"web\"}") || 1;
            });

            return result ? BuildHttpResponse(200, "OK", "application/json; charset=utf-8", "{\"accepted\":true}")
                : BuildHttpResponse(404, "Not Found", "application/json; charset=utf-8", "{\"error\":\"device_not_found\"}");
        }

        std::string ioKind;
        size_t ioChannel = 0;
        int ioValue = 0;
        if (method == "POST" && ParseIoWritePath(remainder, ioKind, ioChannel, ioValue))
        {
            if (!IsValidIoChannel(ioKind, ioChannel))
            {
                return BuildHttpResponse(400, "Bad Request", "application/json; charset=utf-8", "{\"error\":\"invalid_io_channel\"}");
            }

            const int result = WithContext(deviceIndex, [deviceIndex, &ioKind, ioChannel, ioValue](DeviceContext& context) -> int {
                std::vector<PendingEvent> events;
                {
                    std::lock_guard<std::mutex> lock(context.mutex);
                    events = SetIoValueLocked(context, ioKind, ioChannel, ioValue);
                }
                DispatchEvents(deviceIndex, context.channelBinding, events);
                return 1;
            });

            return result ? BuildHttpResponse(200, "OK", "application/json; charset=utf-8", "{\"accepted\":true}")
                : BuildHttpResponse(404, "Not Found", "application/json; charset=utf-8", "{\"error\":\"device_not_found\"}");
        }

        return BuildHttpResponse(404, "Not Found", "application/json; charset=utf-8", "{\"error\":\"not_found\"}");
    }

    std::string HandleHttpRequest(const std::string& request)
    {
        std::istringstream stream(request);
        std::string method;
        std::string path;
        std::string version;
        stream >> method >> path >> version;

        if (method.empty() || path.empty())
        {
            return BuildHttpResponse(400, "Bad Request", "application/json; charset=utf-8", "{\"error\":\"bad_request\"}");
        }

        if (path.rfind("/api/", 0) == 0)
        {
            return HandleApiRequest(method, path);
        }

        if (method != "GET")
        {
            return BuildHttpResponse(405, "Method Not Allowed", "application/json; charset=utf-8", "{\"error\":\"method_not_allowed\"}");
        }

        const std::string relativePath = NormalizeStaticPath(path);
        if (relativePath.empty())
        {
            return BuildHttpResponse(403, "Forbidden", "application/json; charset=utf-8", "{\"error\":\"forbidden\"}");
        }

        const std::string filePath = GetWebRootPath() + relativePath;
        const std::string body = ReadTextFile(filePath);
        if (body.empty())
        {
            return BuildHttpResponse(404, "Not Found", "application/json; charset=utf-8", "{\"error\":\"not_found\"}");
        }

        return BuildHttpResponse(200, "OK", ContentTypeForPath(filePath), body);
    }

    bool SendAll(SOCKET clientSocket, const std::string& response)
    {
        const char* data = response.data();
        int remaining = static_cast<int>(response.size());
        while (remaining > 0)
        {
            const int sent = send(clientSocket, data, remaining, 0);
            if (sent <= 0)
            {
                return false;
            }
            data += sent;
            remaining -= sent;
        }
        return true;
    }

    bool ParseHttpRequestLine(const std::string& request, std::string& method, std::string& path)
    {
        std::istringstream stream(request);
        std::string version;
        stream >> method >> path >> version;
        return !method.empty() && !path.empty();
    }

    bool TryParseEventPath(const std::string& method, const std::string& path, uint8& deviceIndex)
    {
        if (method != "GET")
        {
            return false;
        }

        const std::string prefix = "/api/instances/";
        if (path.rfind(prefix, 0) != 0)
        {
            return false;
        }

        std::string remainder;
        return ParseDeviceIndexSegment(path, prefix.size(), deviceIndex, remainder) && remainder == "events";
    }

    bool TryParseWebSocketPath(const std::string& method, const std::string& path, uint8& deviceIndex)
    {
        if (method != "GET")
        {
            return false;
        }

        const std::string prefix = "/api/instances/";
        if (path.rfind(prefix, 0) != 0)
        {
            return false;
        }

        std::string remainder;
        return ParseDeviceIndexSegment(path, prefix.size(), deviceIndex, remainder) && remainder == "ws";
    }

    bool SendWebSocketText(SOCKET clientSocket, const std::string& text)
    {
        std::string frame;
        frame.push_back(static_cast<char>(0x81));
        const size_t size = text.size();
        if (size < 126)
        {
            frame.push_back(static_cast<char>(size));
        }
        else if (size <= 0xFFFF)
        {
            frame.push_back(static_cast<char>(126));
            frame.push_back(static_cast<char>((size >> 8) & 0xFF));
            frame.push_back(static_cast<char>(size & 0xFF));
        }
        else
        {
            return false;
        }
        frame.append(text);
        return SendAll(clientSocket, frame);
    }

    bool TryReceiveWebSocketText(SOCKET clientSocket, std::string& text, bool& closed)
    {
        closed = false;
        BYTE header[2] = { 0 };
        const int headerBytes = recv(clientSocket, reinterpret_cast<char*>(header), 2, 0);
        if (headerBytes == SOCKET_ERROR)
        {
            const int error = WSAGetLastError();
            return error == WSAEWOULDBLOCK ? false : (closed = true, false);
        }
        if (headerBytes == 0)
        {
            closed = true;
            return false;
        }
        if (headerBytes < 2)
        {
            closed = true;
            return false;
        }

        const BYTE opcode = header[0] & 0x0F;
        if (opcode == 0x8)
        {
            closed = true;
            return false;
        }
        if (opcode != 0x1)
        {
            return false;
        }

        const bool masked = (header[1] & 0x80) != 0;
        unsigned long long payloadLength = header[1] & 0x7F;
        if (payloadLength == 126)
        {
            BYTE extended[2] = { 0 };
            if (recv(clientSocket, reinterpret_cast<char*>(extended), 2, 0) != 2)
            {
                closed = true;
                return false;
            }
            payloadLength = (static_cast<unsigned long long>(extended[0]) << 8) | extended[1];
        }
        else if (payloadLength == 127)
        {
            closed = true;
            return false;
        }

        BYTE mask[4] = { 0 };
        if (masked && recv(clientSocket, reinterpret_cast<char*>(mask), 4, 0) != 4)
        {
            closed = true;
            return false;
        }
        if (payloadLength > 65535)
        {
            closed = true;
            return false;
        }

        std::string payload(static_cast<size_t>(payloadLength), '\0');
        size_t received = 0;
        while (received < payload.size())
        {
            const int part = recv(clientSocket, &payload[received], static_cast<int>(payload.size() - received), 0);
            if (part <= 0)
            {
                closed = true;
                return false;
            }
            received += static_cast<size_t>(part);
        }

        if (masked)
        {
            for (size_t index = 0; index < payload.size(); ++index)
            {
                payload[index] = static_cast<char>(payload[index] ^ mask[index % 4]);
            }
        }
        text = payload;
        return true;
    }

    std::string BuildWebSocketMessage(const char* type, uint8 deviceIndex, const std::string& payload)
    {
        std::ostringstream message;
        message << "{\"type\":\"" << type << "\",\"device_index\":" << static_cast<int>(deviceIndex)
            << ",\"payload\":" << payload << "}";
        return message.str();
    }

    void HandleWebSocketCommand(uint8 deviceIndex, const std::string& message)
    {
        const std::string type = ExtractJsonStringField(message, "type");
        if (type == "io.set")
        {
            const std::string kind = ExtractJsonStringField(message, "kind");
            int channel = -1;
            int value = 0;
            if (!ExtractJsonIntField(message, "channel", channel)
                || !ExtractJsonIntField(message, "value", value)
                || channel < 0
                || !IsValidIoChannel(kind, static_cast<size_t>(channel)))
            {
                return;
            }

            WithContext(deviceIndex, [deviceIndex, &kind, channel, value](DeviceContext& context) -> int {
                std::vector<PendingEvent> events;
                {
                    std::lock_guard<std::mutex> lock(context.mutex);
                    events = SetIoValueLocked(context, kind, static_cast<size_t>(channel), value);
                }
                DispatchEvents(deviceIndex, context.channelBinding, events);
                return 1;
            });
        }
        else if (type == "command")
        {
            const std::string name = ExtractJsonStringField(message, "name");
            WithContext(deviceIndex, [deviceIndex, &name](DeviceContext& context) -> int {
                if (name == "reset")
                {
                    {
                        std::lock_guard<std::mutex> lock(context.mutex);
                        ResetStateLocked(context);
                    }
                    return context.channelBinding.DispatchEventJson(deviceIndex, "simulator.reset", "{\"source\":\"websocket\"}") || 1;
                }

                if (name == "lapbar_down" || name == "lapbar_up")
                {
                    {
                        std::lock_guard<std::mutex> lock(context.mutex);
                        ApplyLapBarCommandLocked(context, name == "lapbar_down" ? LapBarCommand::Down : LapBarCommand::Up);
                    }
                    return context.channelBinding.DispatchEventJson(deviceIndex, "motion.lap_bar.command", name == "lapbar_down" ? "{\"command\":\"down\",\"source\":\"websocket\"}" : "{\"command\":\"up\",\"source\":\"websocket\"}") || 1;
                }

                if (name == "carrier_presentation" || name == "carrier_parked" || name == "carrier_hold")
                {
                    const CarrierCommand command = name == "carrier_presentation"
                        ? CarrierCommand::ToPresentation
                        : (name == "carrier_parked" ? CarrierCommand::ToParked : CarrierCommand::Hold);
                    const char* payload = name == "carrier_presentation"
                        ? "{\"command\":\"to_presentation\",\"source\":\"websocket\"}"
                        : (name == "carrier_parked" ? "{\"command\":\"to_parked\",\"source\":\"websocket\"}" : "{\"command\":\"hold\",\"source\":\"websocket\"}");
                    {
                        std::lock_guard<std::mutex> lock(context.mutex);
                        ApplyCarrierCommandLocked(context, command);
                    }
                    return context.channelBinding.DispatchEventJson(deviceIndex, "carrier.position.command", payload) || 1;
                }

                if (name == "open" || name == "close")
                {
                    {
                        std::lock_guard<std::mutex> lock(context.mutex);
                        ApplyDoorCommandLocked(context, name == "open" ? DoorCommand::Open : DoorCommand::Close);
                    }
                    return context.channelBinding.DispatchEventJson(deviceIndex, "motion.door.command", name == "open" ? "{\"command\":\"open\",\"source\":\"websocket\"}" : "{\"command\":\"close\",\"source\":\"websocket\"}") || 1;
                }
                return 0;
            });
        }
    }

    void HandleWebSocketClient(SOCKET clientSocket, const std::string& request, uint8 deviceIndex)
    {
        const std::string key = ExtractHttpHeader(request, "Sec-WebSocket-Key");
        const std::string acceptKey = BuildWebSocketAcceptKey(key);
        if (acceptKey.empty() || !SendAll(clientSocket, BuildWebSocketHandshakeResponse(acceptKey)))
        {
            shutdown(clientSocket, SD_BOTH);
            closesocket(clientSocket);
            return;
        }

        u_long nonBlocking = 1;
        ioctlsocket(clientSocket, FIONBIO, &nonBlocking);

        std::string lastSnapshot;
        std::string lastCapabilities;
        while (g_webServer.running.load())
        {
            std::string incoming;
            bool closed = false;
            if (TryReceiveWebSocketText(clientSocket, incoming, closed))
            {
                HandleWebSocketCommand(deviceIndex, incoming);
            }
            if (closed)
            {
                break;
            }

            std::string snapshot;
            std::string capabilities;
            const int exists = WithContext(deviceIndex, [&snapshot, &capabilities](DeviceContext& context) -> int {
                std::lock_guard<std::mutex> lock(context.mutex);
                snapshot = BuildSnapshotJson(context);
                capabilities = BuildCapabilitiesJson(context);
                return 1;
            });
            if (!exists)
            {
                break;
            }

            if (capabilities != lastCapabilities)
            {
                if (!SendWebSocketText(clientSocket, BuildWebSocketMessage("capabilities", deviceIndex, capabilities)))
                {
                    break;
                }
                lastCapabilities = capabilities;
            }
            if (snapshot != lastSnapshot)
            {
                if (!SendWebSocketText(clientSocket, BuildWebSocketMessage("snapshot", deviceIndex, snapshot)))
                {
                    break;
                }
                lastSnapshot = snapshot;
            }

            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }

        shutdown(clientSocket, SD_BOTH);
        closesocket(clientSocket);
    }

    void HandleEventStreamClient(SOCKET clientSocket, uint8 deviceIndex)
    {
        if (!SendAll(clientSocket, BuildSseHeaders()))
        {
            shutdown(clientSocket, SD_BOTH);
            closesocket(clientSocket);
            return;
        }

        std::string lastSnapshot;
        std::string lastCapabilities;
        long long lastHeartbeatMs = 0;

        while (g_webServer.running.load())
        {
            std::string snapshot;
            std::string capabilities;
            const int exists = WithContext(deviceIndex, [&snapshot, &capabilities](DeviceContext& context) -> int {
                std::lock_guard<std::mutex> lock(context.mutex);
                snapshot = BuildSnapshotJson(context);
                capabilities = BuildCapabilitiesJson(context);
                return 1;
            });

            if (!exists)
            {
                break;
            }

            if (capabilities != lastCapabilities)
            {
                if (!SendAll(clientSocket, BuildSseEvent("capabilities", capabilities)))
                {
                    break;
                }
                lastCapabilities = capabilities;
            }

            if (snapshot != lastSnapshot)
            {
                if (!SendAll(clientSocket, BuildSseEvent("snapshot", snapshot)))
                {
                    break;
                }
                lastSnapshot = snapshot;
                lastHeartbeatMs = NowSteadyMs();
            }
            else if (NowSteadyMs() - lastHeartbeatMs >= 1000)
            {
                if (!SendAll(clientSocket, ": ping\n\n"))
                {
                    break;
                }
                lastHeartbeatMs = NowSteadyMs();
            }

            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }

        shutdown(clientSocket, SD_BOTH);
        closesocket(clientSocket);
    }

    void HandleHttpClient(SOCKET clientSocket)
    {
        char buffer[8192] = { 0 };
        const int received = recv(clientSocket, buffer, static_cast<int>(sizeof(buffer) - 1), 0);
        if (received > 0)
        {
            const std::string request(buffer, buffer + received);
            std::string method;
            std::string path;
            uint8 eventDeviceIndex = 0;
            uint8 webSocketDeviceIndex = 0;
            if (ParseHttpRequestLine(request, method, path) && TryParseWebSocketPath(method, path, webSocketDeviceIndex))
            {
                HandleWebSocketClient(clientSocket, request, webSocketDeviceIndex);
                return;
            }
            if (ParseHttpRequestLine(request, method, path) && TryParseEventPath(method, path, eventDeviceIndex))
            {
                HandleEventStreamClient(clientSocket, eventDeviceIndex);
                return;
            }

            const std::string response = HandleHttpRequest(request);
            SendAll(clientSocket, response);
        }
        shutdown(clientSocket, SD_BOTH);
        closesocket(clientSocket);
    }

    void WebServerLoop(int port)
    {
        WSADATA wsaData = {};
        if (WSAStartup(MAKEWORD(2, 2), &wsaData) != 0)
        {
            g_webServer.running.store(false);
            return;
        }

        SOCKET listenSocket = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (listenSocket == INVALID_SOCKET)
        {
            WSACleanup();
            g_webServer.running.store(false);
            return;
        }

        sockaddr_in service = {};
        service.sin_family = AF_INET;
        service.sin_port = htons(static_cast<u_short>(port));
        inet_pton(AF_INET, "127.0.0.1", &service.sin_addr);

        if (bind(listenSocket, reinterpret_cast<SOCKADDR*>(&service), sizeof(service)) == SOCKET_ERROR || listen(listenSocket, SOMAXCONN) == SOCKET_ERROR)
        {
            closesocket(listenSocket);
            WSACleanup();
            g_webServer.running.store(false);
            return;
        }

        {
            std::lock_guard<std::mutex> lock(g_webServerMutex);
            g_webServer.listenSocket = listenSocket;
        }

        while (g_webServer.running.load())
        {
            fd_set readSet;
            FD_ZERO(&readSet);
            FD_SET(listenSocket, &readSet);
            timeval timeout = {};
            timeout.tv_sec = 0;
            timeout.tv_usec = 250000;
            const int ready = select(0, &readSet, nullptr, nullptr, &timeout);
            if (ready <= 0)
            {
                continue;
            }

            SOCKET clientSocket = accept(listenSocket, nullptr, nullptr);
            if (clientSocket != INVALID_SOCKET)
            {
                std::thread(HandleHttpClient, clientSocket).detach();
            }
        }

        closesocket(listenSocket);
        {
            std::lock_guard<std::mutex> lock(g_webServerMutex);
            g_webServer.listenSocket = INVALID_SOCKET;
        }
        WSACleanup();
    }

    void StartWebServerIfNeeded(int port)
    {
        if (port <= 0)
        {
            return;
        }

        std::thread oldWorker;
        {
            std::lock_guard<std::mutex> lock(g_webServerMutex);
            if (g_webServer.running.load())
            {
                return;
            }

            if (g_webServer.worker.joinable())
            {
                oldWorker = std::move(g_webServer.worker);
            }
        }

        if (oldWorker.joinable())
        {
            oldWorker.join();
        }

        {
            std::lock_guard<std::mutex> lock(g_webServerMutex);
            if (g_webServer.running.load())
            {
                return;
            }

            g_webServer.port = port;
            g_webServer.running.store(true);
            g_webServer.worker = std::thread(WebServerLoop, port);
        }
    }

    bool HasWebEnabledContextLocked()
    {
        for (const auto& contextPair : g_contexts)
        {
            if (contextPair.second.config.webEnabled)
            {
                return true;
            }
        }
        return false;
    }

    void StopWebServerIfUnused()
    {
        {
            std::lock_guard<std::mutex> contextsLock(g_contextsMutex);
            if (HasWebEnabledContextLocked())
            {
                return;
            }
        }

        std::thread worker;
        {
            std::lock_guard<std::mutex> lock(g_webServerMutex);
            if (!g_webServer.running.load())
            {
                if (g_webServer.worker.joinable())
                {
                    worker = std::move(g_webServer.worker);
                }
            }
            else
            {
                g_webServer.running.store(false);
                worker = std::move(g_webServer.worker);
            }

            if (!worker.joinable())
            {
                return;
            }
        }

        if (worker.joinable())
        {
            worker.join();
        }
    }

    void ResetStateLocked(DeviceContext& context)
    {
        context.doStatus.fill(0);
        context.diStatus.fill(0);
        context.adStatus.fill(0);
        context.effectStatus.fill(0);
        context.diStatus[kDiSystemReady] = 1;
        context.diStatus[kDiMotionEnabled] = 1;
        context.diStatus[kDiEffectEnabled] = 1;
        context.doorMoving = false;
        context.doorOpened = false;
        context.doorStartPercent = 0;
        context.doorTargetPercent = 0;
        context.doorStartedMs = 0;
        context.lapBarMoving = false;
        context.lapBarLocked = false;
        context.lapBarStartPercent = 0;
        context.lapBarTargetPercent = 0;
        context.lapBarStartedMs = 0;
        context.carrierMoving = false;
        context.carrierHolding = false;
        context.carrierStartPercent = 0;
        context.carrierTargetPercent = 0;
        context.carrierStartedMs = 0;
        SetDoorFeedbackLocked(context, 0, false, 0);
        SetLapBarFeedbackLocked(context, 0, false, 0);
        SetCarrierFeedbackLocked(context, 0, false, 0, false);
    }

    void StartDoorMotionLocked(DeviceContext& context, int targetPercent)
    {
        const int currentPercent = context.adStatus[kAdDoorPositionPercent];
        const int clampedTarget = std::max(0, std::min(100, targetPercent));
        context.doorMoving = currentPercent != clampedTarget;
        context.doorOpened = clampedTarget >= 100 && !context.doorMoving;
        context.doorStartPercent = currentPercent;
        context.doorTargetPercent = clampedTarget;
        context.doorStartedMs = NowSteadyMs();
        SetDoorFeedbackLocked(context, currentPercent, context.doorMoving, clampedTarget);
    }

    void ApplyDoorCommandLocked(DeviceContext& context, DoorCommand command)
    {
        if (command == DoorCommand::Open)
        {
            StartDoorMotionLocked(context, 100);
        }
        else if (command == DoorCommand::Close)
        {
            StartDoorMotionLocked(context, 0);
        }
    }

    void StartLapBarMotionLocked(DeviceContext& context, int targetPercent)
    {
        const int currentPercent = context.adStatus[kAdLapBarPositionPercent];
        const int clampedTarget = std::max(0, std::min(100, targetPercent));
        context.lapBarMoving = currentPercent != clampedTarget;
        context.lapBarLocked = clampedTarget >= 100 && !context.lapBarMoving;
        context.lapBarStartPercent = currentPercent;
        context.lapBarTargetPercent = clampedTarget;
        context.lapBarStartedMs = NowSteadyMs();
        SetLapBarFeedbackLocked(context, currentPercent, context.lapBarMoving, clampedTarget);
    }

    void ApplyLapBarCommandLocked(DeviceContext& context, LapBarCommand command)
    {
        if (command == LapBarCommand::Down)
        {
            StartLapBarMotionLocked(context, 100);
        }
        else if (command == LapBarCommand::Up)
        {
            StartLapBarMotionLocked(context, 0);
        }
    }

    void StartCarrierMotionLocked(DeviceContext& context, int targetPercent)
    {
        const int currentPercent = context.adStatus[kAdCarrierPositionPercent];
        const int clampedTarget = std::max(0, std::min(100, targetPercent));
        context.carrierMoving = currentPercent != clampedTarget;
        context.carrierHolding = false;
        context.carrierStartPercent = currentPercent;
        context.carrierTargetPercent = clampedTarget;
        context.carrierStartedMs = NowSteadyMs();
        SetCarrierFeedbackLocked(context, currentPercent, context.carrierMoving, clampedTarget, false);
    }

    void ApplyCarrierCommandLocked(DeviceContext& context, CarrierCommand command)
    {
        if (command == CarrierCommand::ToPresentation)
        {
            StartCarrierMotionLocked(context, 100);
        }
        else if (command == CarrierCommand::ToParked)
        {
            StartCarrierMotionLocked(context, 0);
        }
        else if (command == CarrierCommand::Hold)
        {
            context.carrierMoving = false;
            context.carrierHolding = true;
            SetCarrierFeedbackLocked(context, context.adStatus[kAdCarrierPositionPercent], false, context.adStatus[kAdCarrierPositionPercent], true);
        }
    }

    std::vector<PendingEvent> ApplyDoStatusLocked(DeviceContext& context, const short* inputStatus, size_t inputCount)
    {
        std::vector<PendingEvent> events;
        if (!inputStatus)
        {
            return events;
        }

        std::array<short, kDoCount> previousStatus = context.doStatus;
        const size_t copyCount = std::min(kDoCount, inputCount);
        for (size_t channelIndex = 0; channelIndex < copyCount; ++channelIndex)
        {
            context.doStatus[channelIndex] = inputStatus[channelIndex];
        }

        if (context.doStatus[kChannelReset] != 0 && previousStatus[kChannelReset] == 0)
        {
            ResetStateLocked(context);
            events.push_back({ "simulator.reset", "{\"source\":\"do\"}" });
            return events;
        }

        for (size_t effectIndex = 0; effectIndex < kEffectCount; ++effectIndex)
        {
            const size_t channelIndex = kChannelEffectBase + effectIndex;
            const short enabled = context.doStatus[channelIndex] != 0 ? 1 : 0;
            if (context.effectStatus[effectIndex] != enabled)
            {
                context.effectStatus[effectIndex] = enabled;
                context.diStatus[kDiEffectBase + effectIndex] = static_cast<BYTE>(enabled);
                std::string payload = std::string("{\"name\":\"") + kEffectNames[effectIndex] + "\",\"enabled\":" + (enabled ? "true" : "false") + "}";
                events.push_back({ "motion.effect.changed", payload });
            }
        }

        if ((context.doStatus[kChannelSeatBeltLock] != 0 && previousStatus[kChannelSeatBeltLock] == 0)
            || (context.doStatus[kChannelLapBarDown] != 0 && previousStatus[kChannelLapBarDown] == 0))
        {
            ApplyLapBarCommandLocked(context, LapBarCommand::Down);
            events.push_back({ "motion.lap_bar.command", "{\"command\":\"down\",\"source\":\"do\"}" });
        }
        else if (context.doStatus[kChannelLapBarUp] != 0 && previousStatus[kChannelLapBarUp] == 0)
        {
            ApplyLapBarCommandLocked(context, LapBarCommand::Up);
            events.push_back({ "motion.lap_bar.command", "{\"command\":\"up\",\"source\":\"do\"}" });
        }

        if (context.doStatus[kChannelCarrierToPresentation] != 0 && previousStatus[kChannelCarrierToPresentation] == 0)
        {
            ApplyCarrierCommandLocked(context, CarrierCommand::ToPresentation);
            events.push_back({ "carrier.position.command", "{\"command\":\"to_presentation\",\"source\":\"do\"}" });
        }
        else if (context.doStatus[kChannelCarrierToParked] != 0 && previousStatus[kChannelCarrierToParked] == 0)
        {
            ApplyCarrierCommandLocked(context, CarrierCommand::ToParked);
            events.push_back({ "carrier.position.command", "{\"command\":\"to_parked\",\"source\":\"do\"}" });
        }
        else if (context.doStatus[kChannelCarrierHold] != 0 && previousStatus[kChannelCarrierHold] == 0)
        {
            ApplyCarrierCommandLocked(context, CarrierCommand::Hold);
            events.push_back({ "carrier.position.command", "{\"command\":\"hold\",\"source\":\"do\"}" });
        }

        if (context.doStatus[kChannelDoorOpen] != 0 && previousStatus[kChannelDoorOpen] == 0)
        {
            ApplyDoorCommandLocked(context, DoorCommand::Open);
            events.push_back({ "motion.door.command", "{\"command\":\"open\",\"source\":\"do\"}" });
        }
        else if (context.doStatus[kChannelDoorClose] != 0 && previousStatus[kChannelDoorClose] == 0)
        {
            ApplyDoorCommandLocked(context, DoorCommand::Close);
            events.push_back({ "motion.door.command", "{\"command\":\"close\",\"source\":\"do\"}" });
        }

        if (context.doStatus[kChannelPitch] != previousStatus[kChannelPitch]
            || context.doStatus[kChannelYaw] != previousStatus[kChannelYaw]
            || context.doStatus[kChannelRoll] != previousStatus[kChannelRoll])
        {
            std::ostringstream payload;
            payload << "{\"pitch\":" << context.doStatus[kChannelPitch]
                << ",\"yaw\":" << context.doStatus[kChannelYaw]
                << ",\"roll\":" << context.doStatus[kChannelRoll]
                << ",\"duration_ms\":" << context.doStatus[kChannelDuration]
                << "}";
            events.push_back({ "motion.pose.changed", payload.str() });
        }

        return events;
    }

    std::vector<PendingEvent> TickLocked(DeviceContext& context)
    {
        std::vector<PendingEvent> events;
        const long long nowMs = NowSteadyMs();

        if (context.doorMoving)
        {
            const long long elapsedMs = std::max<long long>(0, nowMs - context.doorStartedMs);
            const double progress = std::min(1.0, static_cast<double>(elapsedMs) / static_cast<double>(context.config.doorDurationMs));
            const int percent = static_cast<int>(context.doorStartPercent + ((context.doorTargetPercent - context.doorStartPercent) * progress));
            SetDoorFeedbackLocked(context, percent, progress < 1.0, context.doorTargetPercent);

            if (progress >= 1.0)
            {
                context.doorMoving = false;
                context.doorOpened = context.doorTargetPercent >= 100;
                SetDoorFeedbackLocked(context, context.doorTargetPercent, false, context.doorTargetPercent);
                events.push_back({ "motion.door.completed", BuildDoorPayloadJson(context) });
            }
        }

        if (context.lapBarMoving)
        {
            const long long elapsedMs = std::max<long long>(0, nowMs - context.lapBarStartedMs);
            const double progress = std::min(1.0, static_cast<double>(elapsedMs) / static_cast<double>(context.config.lapBarDurationMs));
            const int percent = static_cast<int>(context.lapBarStartPercent + ((context.lapBarTargetPercent - context.lapBarStartPercent) * progress));
            SetLapBarFeedbackLocked(context, percent, progress < 1.0, context.lapBarTargetPercent);

            if (progress >= 1.0)
            {
                context.lapBarMoving = false;
                context.lapBarLocked = context.lapBarTargetPercent >= 100;
                SetLapBarFeedbackLocked(context, context.lapBarTargetPercent, false, context.lapBarTargetPercent);
                events.push_back({ "motion.lap_bar.completed", BuildLapBarPayloadJson(context) });
            }
        }

        if (context.carrierMoving)
        {
            const long long elapsedMs = std::max<long long>(0, nowMs - context.carrierStartedMs);
            const double progress = std::min(1.0, static_cast<double>(elapsedMs) / static_cast<double>(context.config.carrierDurationMs));
            const int percent = static_cast<int>(context.carrierStartPercent + ((context.carrierTargetPercent - context.carrierStartPercent) * progress));
            SetCarrierFeedbackLocked(context, percent, progress < 1.0, context.carrierTargetPercent, false);

            if (progress >= 1.0)
            {
                context.carrierMoving = false;
                SetCarrierFeedbackLocked(context, context.carrierTargetPercent, false, context.carrierTargetPercent, false);
                events.push_back({ "carrier.position.completed", BuildCarrierPayloadJson(context) });
            }
        }

        return events;
    }

    void DispatchEvents(uint8 deviceIndex, const ioui::PluginChannelBinding& binding, const std::vector<PendingEvent>& events)
    {
        for (const PendingEvent& pendingEvent : events)
        {
            binding.DispatchEventJson(deviceIndex, pendingEvent.name, pendingEvent.payloadJson);
        }
    }

    void WorkerLoop(uint8 deviceIndex)
    {
        while (true)
        {
            DeviceContext* context = nullptr;
            {
                std::lock_guard<std::mutex> contextsLock(g_contextsMutex);
                auto contextIt = g_contexts.find(deviceIndex);
                if (contextIt == g_contexts.end())
                {
                    return;
                }
                context = &contextIt->second;
            }

            if (!context->running.load())
            {
                return;
            }

            std::vector<PendingEvent> events;
            {
                std::lock_guard<std::mutex> lock(context->mutex);
                events = TickLocked(*context);
            }
            DispatchEvents(deviceIndex, context->channelBinding, events);
            std::this_thread::sleep_for(std::chrono::milliseconds(context->config.tickMs));
        }
    }

    int WithContext(uint8 deviceIndex, const std::function<int(DeviceContext&)>& action)
    {
        std::lock_guard<std::mutex> contextsLock(g_contextsMutex);
        auto contextIt = g_contexts.find(deviceIndex);
        if (contextIt == g_contexts.end())
        {
            return 0;
        }
        return action(contextIt->second);
    }

    int HandleRpcRequest(uint8 deviceIndex, DeviceContext& context, const std::string& request)
    {
        const std::string requestId = ExtractJsonStringField(request, "requestId");
        const std::string topic = ExtractJsonStringField(request, "topic");
        if (requestId.empty())
        {
            return 0;
        }

        if (topic == "plugin.capabilities" || topic == "simulator.capabilities")
        {
            std::lock_guard<std::mutex> lock(context.mutex);
            return context.channelBinding.DispatchRpcResponseJson(deviceIndex, requestId, true, BuildCapabilitiesJson(context));
        }

        if (topic == "simulator.snapshot")
        {
            std::lock_guard<std::mutex> lock(context.mutex);
            return context.channelBinding.DispatchRpcResponseJson(deviceIndex, requestId, true, BuildSnapshotJson(context));
        }

        if (topic == "simulator.io.snapshot" || topic == "io.snapshot")
        {
            std::lock_guard<std::mutex> lock(context.mutex);
            return context.channelBinding.DispatchRpcResponseJson(deviceIndex, requestId, true, BuildIoSnapshotJson(context));
        }

        if (topic == "simulator.io.set" || topic == "io.set")
        {
            const std::string kind = ExtractJsonStringField(request, "kind");
            int channelIndex = -1;
            int value = 0;
            if (!ExtractJsonIntField(request, "channel", channelIndex)
                || !ExtractJsonIntField(request, "value", value)
                || channelIndex < 0
                || !IsValidIoChannel(kind, static_cast<size_t>(channelIndex)))
            {
                return context.channelBinding.DispatchRpcResponseJson(deviceIndex, requestId, false, std::string(), "invalid_io_request", "invalid io kind, channel or value");
            }

            std::vector<PendingEvent> events;
            {
                std::lock_guard<std::mutex> lock(context.mutex);
                events = SetIoValueLocked(context, kind, static_cast<size_t>(channelIndex), value);
            }
            DispatchEvents(deviceIndex, context.channelBinding, events);
            return context.channelBinding.DispatchRpcResponseJson(deviceIndex, requestId, true, "{\"accepted\":true}");
        }

        if (topic == "simulator.reset" || topic == "motion.reset")
        {
            {
                std::lock_guard<std::mutex> lock(context.mutex);
                ResetStateLocked(context);
            }
            context.channelBinding.DispatchEventJson(deviceIndex, "simulator.reset", "{\"source\":\"rpc\"}");
            return context.channelBinding.DispatchRpcResponseJson(deviceIndex, requestId, true, "{\"accepted\":true}");
        }

        if (topic == "motion.door.open" || topic == "simulator.door.open")
        {
            {
                std::lock_guard<std::mutex> lock(context.mutex);
                ApplyDoorCommandLocked(context, DoorCommand::Open);
            }
            context.channelBinding.DispatchEventJson(deviceIndex, "motion.door.command", "{\"command\":\"open\",\"source\":\"rpc\"}");
            return context.channelBinding.DispatchRpcResponseJson(deviceIndex, requestId, true, "{\"accepted\":true}");
        }

        if (topic == "motion.door.close" || topic == "simulator.door.close")
        {
            {
                std::lock_guard<std::mutex> lock(context.mutex);
                ApplyDoorCommandLocked(context, DoorCommand::Close);
            }
            context.channelBinding.DispatchEventJson(deviceIndex, "motion.door.command", "{\"command\":\"close\",\"source\":\"rpc\"}");
            return context.channelBinding.DispatchRpcResponseJson(deviceIndex, requestId, true, "{\"accepted\":true}");
        }

        if (topic == "motion.lap_bar.down" || topic == "simulator.lap_bar.down")
        {
            {
                std::lock_guard<std::mutex> lock(context.mutex);
                ApplyLapBarCommandLocked(context, LapBarCommand::Down);
            }
            context.channelBinding.DispatchEventJson(deviceIndex, "motion.lap_bar.command", "{\"command\":\"down\",\"source\":\"rpc\"}");
            return context.channelBinding.DispatchRpcResponseJson(deviceIndex, requestId, true, "{\"accepted\":true}");
        }

        if (topic == "motion.lap_bar.up" || topic == "simulator.lap_bar.up")
        {
            {
                std::lock_guard<std::mutex> lock(context.mutex);
                ApplyLapBarCommandLocked(context, LapBarCommand::Up);
            }
            context.channelBinding.DispatchEventJson(deviceIndex, "motion.lap_bar.command", "{\"command\":\"up\",\"source\":\"rpc\"}");
            return context.channelBinding.DispatchRpcResponseJson(deviceIndex, requestId, true, "{\"accepted\":true}");
        }

        if (topic == "carrier.position.to_presentation" || topic == "simulator.carrier.to_presentation")
        {
            {
                std::lock_guard<std::mutex> lock(context.mutex);
                ApplyCarrierCommandLocked(context, CarrierCommand::ToPresentation);
            }
            context.channelBinding.DispatchEventJson(deviceIndex, "carrier.position.command", "{\"command\":\"to_presentation\",\"source\":\"rpc\"}");
            return context.channelBinding.DispatchRpcResponseJson(deviceIndex, requestId, true, "{\"accepted\":true}");
        }

        if (topic == "carrier.position.to_parked" || topic == "simulator.carrier.to_parked")
        {
            {
                std::lock_guard<std::mutex> lock(context.mutex);
                ApplyCarrierCommandLocked(context, CarrierCommand::ToParked);
            }
            context.channelBinding.DispatchEventJson(deviceIndex, "carrier.position.command", "{\"command\":\"to_parked\",\"source\":\"rpc\"}");
            return context.channelBinding.DispatchRpcResponseJson(deviceIndex, requestId, true, "{\"accepted\":true}");
        }

        if (topic == "carrier.position.hold" || topic == "simulator.carrier.hold")
        {
            {
                std::lock_guard<std::mutex> lock(context.mutex);
                ApplyCarrierCommandLocked(context, CarrierCommand::Hold);
            }
            context.channelBinding.DispatchEventJson(deviceIndex, "carrier.position.command", "{\"command\":\"hold\",\"source\":\"rpc\"}");
            return context.channelBinding.DispatchRpcResponseJson(deviceIndex, requestId, true, "{\"accepted\":true}");
        }

        return context.channelBinding.DispatchRpcResponseJson(deviceIndex, requestId, false, std::string(), "unsupported_topic", "unsupported simulator rpc topic");
    }

    int HandleCommand(uint8 deviceIndex, DeviceContext& context, const std::string& command)
    {
        if (command == "reset")
        {
            {
                std::lock_guard<std::mutex> lock(context.mutex);
                ResetStateLocked(context);
            }
            return context.channelBinding.DispatchEventJson(deviceIndex, "simulator.reset", "{\"source\":\"command\"}");
        }

        if (command == "door.open")
        {
            {
                std::lock_guard<std::mutex> lock(context.mutex);
                ApplyDoorCommandLocked(context, DoorCommand::Open);
            }
            return context.channelBinding.DispatchEventJson(deviceIndex, "motion.door.command", "{\"command\":\"open\",\"source\":\"command\"}");
        }

        if (command == "door.close")
        {
            {
                std::lock_guard<std::mutex> lock(context.mutex);
                ApplyDoorCommandLocked(context, DoorCommand::Close);
            }
            return context.channelBinding.DispatchEventJson(deviceIndex, "motion.door.command", "{\"command\":\"close\",\"source\":\"command\"}");
        }

        if (command == "lapbar.down")
        {
            {
                std::lock_guard<std::mutex> lock(context.mutex);
                ApplyLapBarCommandLocked(context, LapBarCommand::Down);
            }
            return context.channelBinding.DispatchEventJson(deviceIndex, "motion.lap_bar.command", "{\"command\":\"down\",\"source\":\"command\"}");
        }

        if (command == "lapbar.up")
        {
            {
                std::lock_guard<std::mutex> lock(context.mutex);
                ApplyLapBarCommandLocked(context, LapBarCommand::Up);
            }
            return context.channelBinding.DispatchEventJson(deviceIndex, "motion.lap_bar.command", "{\"command\":\"up\",\"source\":\"command\"}");
        }

        if (command == "carrier.presentation")
        {
            {
                std::lock_guard<std::mutex> lock(context.mutex);
                ApplyCarrierCommandLocked(context, CarrierCommand::ToPresentation);
            }
            return context.channelBinding.DispatchEventJson(deviceIndex, "carrier.position.command", "{\"command\":\"to_presentation\",\"source\":\"command\"}");
        }

        if (command == "carrier.parked")
        {
            {
                std::lock_guard<std::mutex> lock(context.mutex);
                ApplyCarrierCommandLocked(context, CarrierCommand::ToParked);
            }
            return context.channelBinding.DispatchEventJson(deviceIndex, "carrier.position.command", "{\"command\":\"to_parked\",\"source\":\"command\"}");
        }

        if (command == "carrier.hold")
        {
            {
                std::lock_guard<std::mutex> lock(context.mutex);
                ApplyCarrierCommandLocked(context, CarrierCommand::Hold);
            }
            return context.channelBinding.DispatchEventJson(deviceIndex, "carrier.position.command", "{\"command\":\"hold\",\"source\":\"command\"}");
        }

        if (command == "snapshot")
        {
            std::lock_guard<std::mutex> lock(context.mutex);
            return context.channelBinding.DispatchText(deviceIndex, "simulator.snapshot", BuildSnapshotJson(context));
        }

        if (command == "io.snapshot")
        {
            std::lock_guard<std::mutex> lock(context.mutex);
            return context.channelBinding.DispatchText(deviceIndex, "simulator.io.snapshot", BuildIoSnapshotJson(context));
        }

        return 0;
    }
}

IOUI_API DeviceInfo* __stdcall Initialize()
{
    g_deviceInfo.InputCount = static_cast<BYTE>(kLegacyIoCount);
    g_deviceInfo.OutputCount = static_cast<BYTE>(kLegacyIoCount);
    g_deviceInfo.AxisCount = static_cast<BYTE>(kLegacyIoCount);
    return &g_deviceInfo;
}

IOUI_API int __stdcall OpenDevice(uint8 deviceIndex)
{
    std::lock_guard<std::mutex> contextsLock(g_contextsMutex);
    if (g_contexts.find(deviceIndex) != g_contexts.end())
    {
        return 1;
    }

    auto insertResult = g_contexts.try_emplace(deviceIndex);
    DeviceContext& context = insertResult.first->second;
    context.config = LoadConfig(deviceIndex);
    ResetStateLocked(context);
    context.running.store(true);
    context.worker = std::thread(WorkerLoop, deviceIndex);
    if (context.config.webEnabled)
    {
        StartWebServerIfNeeded(context.config.webPort);
    }
    return 1;
}

IOUI_API int __stdcall CloseDevice(uint8 deviceIndex)
{
    std::unique_lock<std::mutex> contextsLock(g_contextsMutex);
    auto contextIt = g_contexts.find(deviceIndex);
    if (contextIt == g_contexts.end())
    {
        return 1;
    }

    DeviceContext& context = contextIt->second;
    context.running.store(false);
    std::thread worker = std::move(context.worker);
    contextsLock.unlock();

    if (worker.joinable())
    {
        worker.join();
    }

    contextsLock.lock();
    g_contexts.erase(deviceIndex);
    contextsLock.unlock();
    StopWebServerIfUnused();
    return 1;
}

IOUI_API int __stdcall SetDeviceDO(uint8 deviceIndex, short* InDOStatus)
{
    return WithContext(deviceIndex, [deviceIndex, InDOStatus](DeviceContext& context) -> int {
        std::vector<PendingEvent> events;
        {
            std::lock_guard<std::mutex> lock(context.mutex);
            events = ApplyDoStatusLocked(context, InDOStatus, kLegacyIoCount);
        }
        DispatchEvents(deviceIndex, context.channelBinding, events);
        return 1;
    });
}

IOUI_API int __stdcall GetDeviceDO(uint8 deviceIndex, short* OutDOStatus)
{
    if (!OutDOStatus)
    {
        return 0;
    }

    return WithContext(deviceIndex, [OutDOStatus](DeviceContext& context) -> int {
        std::lock_guard<std::mutex> lock(context.mutex);
        std::memcpy(OutDOStatus, context.doStatus.data(), kLegacyIoCount * sizeof(short));
        return 1;
    });
}

IOUI_API int __stdcall GetDeviceDI(uint8 deviceIndex, BYTE* OutDIStatus)
{
    if (!OutDIStatus)
    {
        return 0;
    }

    return WithContext(deviceIndex, [OutDIStatus](DeviceContext& context) -> int {
        std::lock_guard<std::mutex> lock(context.mutex);
        std::memcpy(OutDIStatus, context.diStatus.data(), kLegacyIoCount * sizeof(BYTE));
        return 1;
    });
}

IOUI_API int __stdcall GetDeviceAD(uint8 deviceIndex, short* OutADStatus)
{
    if (!OutADStatus)
    {
        return 0;
    }

    return WithContext(deviceIndex, [OutADStatus](DeviceContext& context) -> int {
        std::lock_guard<std::mutex> lock(context.mutex);
        std::memcpy(OutADStatus, context.adStatus.data(), kLegacyIoCount * sizeof(short));
        return 1;
    });
}

IOUI_API int __stdcall RefreshStreamingData(uint8 deviceIndex, BYTE* Data, unsigned int Size)
{
    return 0;
}

IOUI_API int __stdcall WritePluginChannel(uint8 deviceIndex, const char* channelName, const BYTE* data, unsigned int size)
{
    if (!channelName)
    {
        return 0;
    }

    return WithContext(deviceIndex, [deviceIndex, channelName, data, size](DeviceContext& context) -> int {
        const std::string channel(channelName);
        if (channel == ioui::ReservedChannels::Capabilities)
        {
            std::lock_guard<std::mutex> lock(context.mutex);
            return context.channelBinding.DispatchText(deviceIndex, ioui::ReservedChannels::Capabilities, BuildCapabilitiesJson(context));
        }

        if (channel == ioui::ReservedChannels::RpcRequest)
        {
            return HandleRpcRequest(deviceIndex, context, ioui::BytesToString(data, size));
        }

        if (channel == "simulator.command")
        {
            return HandleCommand(deviceIndex, context, ioui::BytesToString(data, size));
        }

        return 0;
    });
}

IOUI_API int __stdcall SetPluginChannelDispatcher(uint8 deviceIndex, void* dispatcher, void* userData)
{
    return WithContext(deviceIndex, [dispatcher, userData](DeviceContext& context) -> int {
        return context.channelBinding.SetDispatcher(dispatcher, userData);
    });
}
