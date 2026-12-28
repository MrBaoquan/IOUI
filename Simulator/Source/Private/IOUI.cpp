/** Copyright (c) 2018 Hefei And Technology Co.,Ltd
 *  Author: MrBaoquan
 *  CreateTime: 2018-5-16 10:44
 *  Email: mrma617@gmail.com
 */

#include "IOUIPlatform.h"

#if IOUI_PLATFORM_WINDOWS
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <winsock2.h>
#include <ws2tcpip.h>
#include <wincrypt.h>
#include <windows.h>
#else
#include <arpa/inet.h>
#include <cerrno>
#include <fcntl.h>
#include <netinet/in.h>
#include <strings.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
#if IOUI_PLATFORM_ANDROID
#include <android/log.h>
#endif

using SOCKET = int;
constexpr SOCKET INVALID_SOCKET = -1;
constexpr int SOCKET_ERROR = -1;
constexpr int SD_BOTH = SHUT_RDWR;
using SOCKADDR = sockaddr;
#ifndef MAX_PATH
constexpr size_t MAX_PATH = 4096;
#endif

int closesocket(SOCKET socket)
{
    return close(socket);
}
#endif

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
#include <unordered_map>
#include <vector>

#if IOUI_PLATFORM_WINDOWS
#pragma comment(lib, "Ws2_32.lib")
#pragma comment(lib, "Advapi32.lib")
#endif

#include "IOUI.h"
#include "IOUIChannelHelper.hpp"
#include "Paths.hpp"

namespace dh = DevelopHelper;

namespace
{
#if IOUI_PLATFORM_ANDROID
#define SIMULATOR_LOGI(...) __android_log_print(ANDROID_LOG_INFO, "IOToolkitSimulator", __VA_ARGS__)
#define SIMULATOR_LOGE(...) __android_log_print(ANDROID_LOG_ERROR, "IOToolkitSimulator", __VA_ARGS__)
#else
#define SIMULATOR_LOGI(...) ((void)0)
#define SIMULATOR_LOGE(...) ((void)0)
#endif

    constexpr size_t kDoCount = 256;
    constexpr size_t kDiCount = 256;
    constexpr size_t kAdCount = 256;
    constexpr size_t kLegacyIoCount = 255;
    constexpr size_t kEffectCount = 7;

    // 浏览器端 3D 的数据率上限 = 本推送间隔。50ms(20Hz) 会把 host 的逐帧派发(60Hz)
    // 在 web 侧降采样成 20Hz, 动作因此一顿一顿。16ms ≈ 60Hz, 与派发对齐。
    constexpr int kWebPushIntervalMs = 16;
    constexpr size_t kChannelDuration = 0;
    constexpr size_t kChannelPitch = 1;
    constexpr size_t kChannelYaw = 2;
    constexpr size_t kChannelRoll = 3;
    constexpr size_t kChannelX = 4;
    constexpr size_t kChannelY = 5;
    constexpr size_t kChannelZ = 6;
    constexpr size_t kChannelAngle = 7;
    constexpr size_t kChannelSpeedLevel = 8;
    constexpr size_t kChannelReset = 9;
    constexpr size_t kChannelEmergencyStop = 10;
    constexpr size_t kChannelMotionEnable = 11;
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
    constexpr size_t kDiEmergencyActive = 3;
    constexpr size_t kDiAlarmActive = 4;
    constexpr size_t kDiFaultActive = 5;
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
    // 特效 → AD 强度反馈通道（协议 §3.5.2 C）。-1 表示该特效无标准强度通道。
    // 顺序与 kEffectNames 一致：water / snow / wind / fog / hot / light / vibrate。
    constexpr std::array<int, kEffectCount> kAdEffectLevelChannels = {32, -1, 33, 34, 35, -1, 36};
    constexpr short kDoorFullyOpenAngle = 270;

    const std::array<const char *, kEffectCount> kEffectNames = {
        "water", "snow", "wind", "fog", "hot", "light", "vibrate"};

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
        int effectConfirmMs = 180;
        bool embeddedUiEnabled = false;
        bool webEnabled = false;
        int webPort = 18080;
        std::string webAutoOpen = "resume";

        // 动感平台三维视图约定（经 capabilities 下发给前端，前端不再硬编码）。
        int travelPitchDeg = 30;
        int travelYawDeg = 30;
        int travelRollDeg = 30;
        int travelXMm = 300;
        int travelYMm = 300;
        int travelZMm = 300;
        int travelAngleDeg = 360;
        int legStrokeMinMm = 250;
        int legStrokeMaxMm = 1400;
        // 三维场景比例尺：1 场景单位 = mm_per_unit 毫米。必须与机构几何一致，
        // 否则"几百毫米的行程"会相对"几米的平台"被放大成不合理位移。
        int mmPerUnit = 1000;
    };

    struct PendingEvent
    {
        std::string name;
        std::string payloadJson;
    };

    struct DeviceContext
    {
        std::array<short, kDoCount> doStatus{};
        // V2 高精度镜像: 与 doStatus 同步维护。
        // SetDeviceDOF (float) 时它是权威值; SetDeviceDO (short, V1) 时由 doStatus 反向填充。
        // 快照以 do_f 暴露, 供新消费方取无损失值; do 保持整型不变, 老消费方零影响。
        std::array<float, kDoCount> doStatusF{};
        std::array<BYTE, 513> arrayDmxStaged{};
        std::array<BYTE, 513> arrayDmxOutput{};
        bool arrayManaged = false;
        bool arrayEnabled = false;
        bool arrayReady = false;
        unsigned long long arrayFrames = 0;
        std::array<BYTE, kDiCount> diStatus{};
        std::array<short, kAdCount> adStatus{};
        std::array<short, kEffectCount> effectStatus{};      // 特效实际状态（DI/AD 反馈源）
        std::array<short, kEffectCount> effectCommand{};     // 特效命令状态（DO 解出的目标）
        std::array<short, kEffectCount> effectStart{};       // 本次确认过程的起始状态
        std::array<bool, kEffectCount> effectChanging{};
        std::array<long long, kEffectCount> effectChangedMs{};
        ioui::PluginChannelBinding channelBinding;
        SimulatorConfig config;
        std::thread worker;
        std::atomic<bool> running{false};
        std::mutex mutex;
        bool motionEnabled = true;
        bool emergencyStop = false;
        bool alarmActive = false;
        bool faultActive = false;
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
        std::atomic<bool> running{false};
        SOCKET listenSocket = INVALID_SOCKET;
        int port = 0;
    };

    WebServerState g_webServer;
    std::mutex g_webServerMutex;

    void ResetStateLocked(DeviceContext &context);
    void ApplyDoorCommandLocked(DeviceContext &context, DoorCommand command);
    void ApplyLapBarCommandLocked(DeviceContext &context, LapBarCommand command);
    void ApplyCarrierCommandLocked(DeviceContext &context, CarrierCommand command);
    void FreezeMechanismsLocked(DeviceContext &context);
    std::vector<PendingEvent> UpdateEffectsLocked(DeviceContext &context, bool force);
    std::vector<PendingEvent> ApplyDoStatusLocked(DeviceContext &context, const short *inputStatus, size_t inputCount = kDoCount);
    void DispatchEvents(uint8 deviceIndex, const ioui::PluginChannelBinding &binding, const std::vector<PendingEvent> &events);
    int WithContext(uint8 deviceIndex, const std::function<int(DeviceContext &)> &action);

    char PathSeparator()
    {
#if IOUI_PLATFORM_WINDOWS
        return '\\';
#else
        return '/';
#endif
    }

    std::string JoinPath(const std::string &base, const char *child)
    {
        if (base.empty())
        {
            return child ? std::string(child) : std::string();
        }
        if (base.back() == '/' || base.back() == '\\')
        {
            return base + child;
        }
        return base + PathSeparator() + child;
    }

    std::string GetConfigPath()
    {
        return JoinPath(JoinPath(dh::Paths::Instance().GetConfigDir(), "Simulator"), "config.ini");
    }

    std::string GetWebRootPath()
    {
        return JoinPath(JoinPath(dh::Paths::Instance().GetConfigDir(), "Simulator"), "web") + PathSeparator();
    }

    bool EqualsIgnoreCasePrefix(const std::string &value, const std::string &prefix)
    {
        if (value.size() < prefix.size())
        {
            return false;
        }
#if IOUI_PLATFORM_WINDOWS
        return _strnicmp(value.c_str(), prefix.c_str(), prefix.size()) == 0;
#else
        return strncasecmp(value.c_str(), prefix.c_str(), prefix.size()) == 0;
#endif
    }

    std::string TrimString(const std::string &value)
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

    std::unordered_map<std::string, std::unordered_map<std::string, std::string>> LoadIniFile(const std::string &configPath)
    {
        std::unordered_map<std::string, std::unordered_map<std::string, std::string>> values;
        std::ifstream input(configPath);
        if (!input)
        {
            return values;
        }

        std::string section = "default";
        std::string line;
        while (std::getline(input, line))
        {
            if (!line.empty() && line.back() == '\r')
            {
                line.pop_back();
            }
            line = TrimString(line);
            if (line.empty() || line[0] == '#' || line[0] == ';')
            {
                continue;
            }
            if (line.front() == '[' && line.back() == ']')
            {
                section = TrimString(line.substr(1, line.size() - 2));
                continue;
            }
            const size_t equals = line.find('=');
            if (equals == std::string::npos)
            {
                continue;
            }
            const std::string key = TrimString(line.substr(0, equals));
            std::string value = TrimString(line.substr(equals + 1));
            const size_t comment = value.find_first_of("#;");
            if (comment != std::string::npos)
            {
                value = TrimString(value.substr(0, comment));
            }
            values[section][key] = value;
        }
        return values;
    }

    const std::string *FindIniValue(
        const std::unordered_map<std::string, std::unordered_map<std::string, std::string>> &values,
        const char *section,
        const char *key)
    {
        auto sectionIt = values.find(section ? section : "");
        if (sectionIt == values.end())
        {
            return nullptr;
        }
        auto valueIt = sectionIt->second.find(key ? key : "");
        return valueIt == sectionIt->second.end() ? nullptr : &valueIt->second;
    }

#if !IOUI_PLATFORM_WINDOWS
    bool LastSocketWouldBlock()
    {
        return errno == EWOULDBLOCK || errno == EAGAIN;
    }

    void SetSocketNonBlocking(SOCKET socket)
    {
        const int flags = fcntl(socket, F_GETFL, 0);
        if (flags >= 0)
        {
            fcntl(socket, F_SETFL, flags | O_NONBLOCK);
        }
    }
#endif

    uint32_t RotateLeft(uint32_t value, uint32_t bits)
    {
        return (value << bits) | (value >> (32 - bits));
    }

    std::array<BYTE, 20> Sha1Digest(const std::string &text)
    {
        std::vector<BYTE> data(text.begin(), text.end());
        const uint64_t bitLength = static_cast<uint64_t>(data.size()) * 8u;
        data.push_back(0x80);
        while ((data.size() % 64) != 56)
        {
            data.push_back(0);
        }
        for (int shift = 56; shift >= 0; shift -= 8)
        {
            data.push_back(static_cast<BYTE>((bitLength >> shift) & 0xFF));
        }

        uint32_t h0 = 0x67452301;
        uint32_t h1 = 0xEFCDAB89;
        uint32_t h2 = 0x98BADCFE;
        uint32_t h3 = 0x10325476;
        uint32_t h4 = 0xC3D2E1F0;

        for (size_t chunk = 0; chunk < data.size(); chunk += 64)
        {
            uint32_t words[80] = {};
            for (size_t i = 0; i < 16; ++i)
            {
                const size_t offset = chunk + i * 4;
                words[i] = (static_cast<uint32_t>(data[offset]) << 24) | (static_cast<uint32_t>(data[offset + 1]) << 16) | (static_cast<uint32_t>(data[offset + 2]) << 8) | static_cast<uint32_t>(data[offset + 3]);
            }
            for (size_t i = 16; i < 80; ++i)
            {
                words[i] = RotateLeft(words[i - 3] ^ words[i - 8] ^ words[i - 14] ^ words[i - 16], 1);
            }

            uint32_t a = h0;
            uint32_t b = h1;
            uint32_t c = h2;
            uint32_t d = h3;
            uint32_t e = h4;

            for (size_t i = 0; i < 80; ++i)
            {
                uint32_t f = 0;
                uint32_t k = 0;
                if (i < 20)
                {
                    f = (b & c) | ((~b) & d);
                    k = 0x5A827999;
                }
                else if (i < 40)
                {
                    f = b ^ c ^ d;
                    k = 0x6ED9EBA1;
                }
                else if (i < 60)
                {
                    f = (b & c) | (b & d) | (c & d);
                    k = 0x8F1BBCDC;
                }
                else
                {
                    f = b ^ c ^ d;
                    k = 0xCA62C1D6;
                }
                const uint32_t temp = RotateLeft(a, 5) + f + e + k + words[i];
                e = d;
                d = c;
                c = RotateLeft(b, 30);
                b = a;
                a = temp;
            }

            h0 += a;
            h1 += b;
            h2 += c;
            h3 += d;
            h4 += e;
        }

        const uint32_t hashes[5] = {h0, h1, h2, h3, h4};
        std::array<BYTE, 20> digest{};
        for (size_t i = 0; i < 5; ++i)
        {
            digest[i * 4] = static_cast<BYTE>((hashes[i] >> 24) & 0xFF);
            digest[i * 4 + 1] = static_cast<BYTE>((hashes[i] >> 16) & 0xFF);
            digest[i * 4 + 2] = static_cast<BYTE>((hashes[i] >> 8) & 0xFF);
            digest[i * 4 + 3] = static_cast<BYTE>(hashes[i] & 0xFF);
        }
        return digest;
    }

    std::string BuildSseHeaders()
    {
        return std::string("HTTP/1.1 200 OK\r\n") + "Content-Type: text/event-stream\r\n" + "Cache-Control: no-cache\r\n" + "Connection: keep-alive\r\n" + "Access-Control-Allow-Origin: *\r\n" + "X-Accel-Buffering: no\r\n\r\n";
    }

    std::string BuildSseEvent(const char *eventName, const std::string &data)
    {
        std::ostringstream stream;
        if (eventName && eventName[0] != '\0')
        {
            stream << "event: " << eventName << "\n";
        }
        stream << "data: " << data << "\n\n";
        return stream.str();
    }

    std::string Base64Encode(const BYTE *data, size_t size)
    {
        static const char *table = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        std::string encoded;
        encoded.reserve(((size + 2) / 3) * 4);
        for (size_t offset = 0; offset < size; offset += 3)
        {
            const size_t remaining = size - offset;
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

    std::string TrimHttpHeaderValue(const std::string &value)
    {
        return TrimString(value);
    }

    std::string ExtractHttpHeader(const std::string &request, const char *headerName)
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
            if (EqualsIgnoreCasePrefix(line, wanted))
            {
                return TrimHttpHeaderValue(line.substr(wanted.size()));
            }
        }
        return std::string();
    }

    std::string BuildWebSocketAcceptKey(const std::string &clientKey)
    {
        const std::string source = clientKey + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
#if IOUI_PLATFORM_WINDOWS
        HCRYPTPROV provider = 0;
        HCRYPTHASH hash = 0;
        BYTE digest[20] = {0};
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
        const BOOL ok = CryptHashData(hash, reinterpret_cast<const BYTE *>(source.data()), static_cast<DWORD>(source.size()), 0) && CryptGetHashParam(hash, HP_HASHVAL, digest, &digestSize, 0);
        CryptDestroyHash(hash);
        CryptReleaseContext(provider, 0);
        return ok ? Base64Encode(digest, digestSize) : std::string();
#else
        const auto digest = Sha1Digest(source);
        return Base64Encode(digest.data(), digest.size());
#endif
    }

    std::string BuildWebSocketHandshakeResponse(const std::string &acceptKey)
    {
        return std::string("HTTP/1.1 101 Switching Protocols\r\n") + "Upgrade: websocket\r\n" + "Connection: Upgrade\r\n" + "Sec-WebSocket-Accept: " + acceptKey + "\r\n\r\n";
    }

    int ReadConfigInt(const char *section, const char *key, int defaultValue, const std::string &configPath)
    {
#if IOUI_PLATFORM_WINDOWS
        return GetPrivateProfileIntA(section, key, defaultValue, configPath.c_str());
#else
        const auto values = LoadIniFile(configPath);
        const std::string *value = FindIniValue(values, section, key);
        if (!value)
        {
            return defaultValue;
        }
        try
        {
            return std::stoi(*value);
        }
        catch (...)
        {
            return defaultValue;
        }
#endif
    }

    bool ReadConfigBool(const char *section, const char *key, bool defaultValue, const std::string &configPath)
    {
        return ReadConfigInt(section, key, defaultValue ? 1 : 0, configPath) != 0;
    }

    std::string ReadConfigString(const char *section, const char *key, const char *defaultValue, const std::string &configPath)
    {
#if IOUI_PLATFORM_WINDOWS
        char value[MAX_PATH] = {0};
        GetPrivateProfileStringA(section, key, defaultValue, value, MAX_PATH, configPath.c_str());
        return value;
#else
        const auto values = LoadIniFile(configPath);
        const std::string *value = FindIniValue(values, section, key);
        return value ? *value : (defaultValue ? std::string(defaultValue) : std::string());
#endif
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
        config.effectConfirmMs = std::max(0, ReadConfigInt(deviceSection.c_str(), "effect_confirm_ms", ReadConfigInt("default", "effect_confirm_ms", config.effectConfirmMs, configPath), configPath));
        config.embeddedUiEnabled = ReadConfigBool(deviceSection.c_str(), "embedded_ui", ReadConfigBool("default", "embedded_ui", config.embeddedUiEnabled, configPath), configPath);
        config.webEnabled = ReadConfigBool(deviceSection.c_str(), "web_enabled", ReadConfigBool("default", "web_enabled", config.webEnabled, configPath), configPath);
        config.webPort = ReadConfigInt(deviceSection.c_str(), "web_port", ReadConfigInt("default", "web_port", config.webPort, configPath), configPath);
        config.webAutoOpen = ReadConfigString(deviceSection.c_str(), "web_auto_open", ReadConfigString("default", "web_auto_open", config.webAutoOpen.c_str(), configPath).c_str(), configPath);

        // 动感平台行程与机构几何：三维视图约定由插件统一下发，前端只做兜底默认。
        config.travelPitchDeg = std::max(1, ReadConfigInt(deviceSection.c_str(), "motion_travel_pitch_deg", ReadConfigInt("default", "motion_travel_pitch_deg", config.travelPitchDeg, configPath), configPath));
        config.travelYawDeg = std::max(1, ReadConfigInt(deviceSection.c_str(), "motion_travel_yaw_deg", ReadConfigInt("default", "motion_travel_yaw_deg", config.travelYawDeg, configPath), configPath));
        config.travelRollDeg = std::max(1, ReadConfigInt(deviceSection.c_str(), "motion_travel_roll_deg", ReadConfigInt("default", "motion_travel_roll_deg", config.travelRollDeg, configPath), configPath));
        config.travelXMm = std::max(1, ReadConfigInt(deviceSection.c_str(), "motion_travel_x_mm", ReadConfigInt("default", "motion_travel_x_mm", config.travelXMm, configPath), configPath));
        config.travelYMm = std::max(1, ReadConfigInt(deviceSection.c_str(), "motion_travel_y_mm", ReadConfigInt("default", "motion_travel_y_mm", config.travelYMm, configPath), configPath));
        config.travelZMm = std::max(1, ReadConfigInt(deviceSection.c_str(), "motion_travel_z_mm", ReadConfigInt("default", "motion_travel_z_mm", config.travelZMm, configPath), configPath));
        config.travelAngleDeg = std::max(1, ReadConfigInt(deviceSection.c_str(), "motion_travel_angle_deg", ReadConfigInt("default", "motion_travel_angle_deg", config.travelAngleDeg, configPath), configPath));
        config.legStrokeMinMm = std::max(0, ReadConfigInt(deviceSection.c_str(), "leg_stroke_min_mm", ReadConfigInt("default", "leg_stroke_min_mm", config.legStrokeMinMm, configPath), configPath));
        config.legStrokeMaxMm = std::max(config.legStrokeMinMm + 1, ReadConfigInt(deviceSection.c_str(), "leg_stroke_max_mm", ReadConfigInt("default", "leg_stroke_max_mm", config.legStrokeMaxMm, configPath), configPath));
        config.mmPerUnit = std::max(1, ReadConfigInt(deviceSection.c_str(), "mm_per_unit", ReadConfigInt("default", "mm_per_unit", config.mmPerUnit, configPath), configPath));
        SIMULATOR_LOGI("LoadConfig device=%u path=%s exists=%d web_enabled=%d web_port=%d", static_cast<unsigned int>(deviceIndex), configPath.c_str(), std::ifstream(configPath).good() ? 1 : 0, config.webEnabled ? 1 : 0, config.webPort);
        return config;
    }

    std::string ExtractJsonStringField(const std::string &json, const char *fieldName)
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

    bool ExtractJsonIntField(const std::string &json, const char *fieldName, int &value)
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

        char *endPtr = nullptr;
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

    void UpdateMechanismStatusLocked(DeviceContext &context)
    {
        const bool mechMoving = context.doorMoving || context.lapBarMoving || context.carrierMoving;
        context.diStatus[7] = mechMoving ? 1 : 0;
        context.diStatus[kDiMechMoving] = mechMoving ? 1 : 0;
        context.diStatus[kDiInterlockOk] = context.diStatus[kDiSeatBeltLocked] != 0 ? 1 : 0;
    }

    void SetDoorFeedbackLocked(DeviceContext &context, int percent, bool moving, int targetPercent)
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

    void SetLapBarFeedbackLocked(DeviceContext &context, int percent, bool moving, int targetPercent)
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

    void SetCarrierFeedbackLocked(DeviceContext &context, int percent, bool moving, int targetPercent, bool holding)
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

    /** 急停或去使能时冻结机构：停止斜坡推进并把反馈停在当前位置。 */
    void FreezeMechanismsLocked(DeviceContext &context)
    {
        if (context.doorMoving)
        {
            context.doorMoving = false;
            SetDoorFeedbackLocked(context, context.adStatus[kAdDoorPositionPercent], false, context.adStatus[kAdDoorPositionPercent]);
        }
        if (context.lapBarMoving)
        {
            context.lapBarMoving = false;
            SetLapBarFeedbackLocked(context, context.adStatus[kAdLapBarPositionPercent], false, context.adStatus[kAdLapBarPositionPercent]);
        }
        if (context.carrierMoving)
        {
            context.carrierMoving = false;
            SetCarrierFeedbackLocked(context, context.adStatus[kAdCarrierPositionPercent], false, context.adStatus[kAdCarrierPositionPercent], false);
        }
    }

    /**
     * 推进特效确认过程。DI[16..22] / AD[32..38] 反映的是经 effect_confirm_ms
     * 确认后的实际状态，而不是 DO 命令的即时镜像（协议 §3.5.4 反馈原则）。
     * force=true 时忽略延迟直接到位，用于复位/急停等需要立即一致的场景。
     */
    std::vector<PendingEvent> UpdateEffectsLocked(DeviceContext &context, bool force)
    {
        std::vector<PendingEvent> events;
        const long long nowMs = NowSteadyMs();
        for (size_t effectIndex = 0; effectIndex < kEffectCount; ++effectIndex)
        {
            const short target = context.effectCommand[effectIndex];
            const int adChannel = kAdEffectLevelChannels[effectIndex];
            if (context.effectStatus[effectIndex] == target)
            {
                context.effectChanging[effectIndex] = false;
                if (adChannel >= 0)
                {
                    context.adStatus[adChannel] = ClampPercent(static_cast<int>(target) * 100);
                }
                continue;
            }

            if (!context.effectChanging[effectIndex])
            {
                context.effectChanging[effectIndex] = true;
                context.effectStart[effectIndex] = context.effectStatus[effectIndex];
                context.effectChangedMs[effectIndex] = nowMs;
            }

            const int confirmMs = std::max(1, context.config.effectConfirmMs);
            const long long elapsedMs = std::max<long long>(0, nowMs - context.effectChangedMs[effectIndex]);
            const double progress = force ? 1.0 : std::min(1.0, static_cast<double>(elapsedMs) / static_cast<double>(confirmMs));
            const double level = context.effectStart[effectIndex] + ((target - context.effectStart[effectIndex]) * progress);
            if (adChannel >= 0)
            {
                context.adStatus[adChannel] = ClampPercent(static_cast<int>(level * 100.0));
            }

            if (progress >= 1.0)
            {
                context.effectStatus[effectIndex] = target;
                context.diStatus[kDiEffectBase + effectIndex] = static_cast<BYTE>(target != 0 ? 1 : 0);
                context.effectChanging[effectIndex] = false;
                std::ostringstream payload;
                payload << "{\"name\":\"" << kEffectNames[effectIndex] << "\",\"state\":\"" << (target != 0 ? "on" : "off") << "\"}";
                events.push_back({"motion.effect.changed", payload.str()});
            }
        }
        return events;
    }

    /** 注入/清除告警(alarm)或故障(fault)状态。存在故障时告警位也视为置位。 */
    std::vector<PendingEvent> SetSafetyFlagLocked(DeviceContext &context, const std::string &name, bool active)
    {
        std::vector<PendingEvent> events;
        const bool isFault = name == "fault";
        bool &flag = isFault ? context.faultActive : context.alarmActive;
        if (flag == active)
        {
            return events;
        }

        flag = active;
        context.diStatus[isFault ? kDiFaultActive : kDiAlarmActive] = active ? 1 : 0;
        context.diStatus[kDiAlarmActive] = (context.faultActive || context.alarmActive) ? 1 : 0;

        std::ostringstream payload;
        payload << "{\"name\":\"" << name << "\",\"active\":" << (active ? "true" : "false") << "}";
        events.push_back({"motion.safety.changed", payload.str()});
        return events;
    }

    std::string BuildDoorPayloadJson(const DeviceContext &context)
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

    std::string BuildLapBarPayloadJson(const DeviceContext &context)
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

    std::string BuildCarrierPayloadJson(const DeviceContext &context)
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

    std::string BuildShortArrayJson(const short *values, size_t count)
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

    std::string BuildByteArrayJson(const BYTE *values, size_t count)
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

    // V2: float 数组序列化 (do_f)。默认 6 位有效数字, 足够表达 0.001 级的工程量。
    std::string BuildFloatArrayJson(const float *values, size_t count)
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

    std::string BuildIoSnapshotJson(const DeviceContext &context)
    {
        std::ostringstream snapshot;
        snapshot << "{\"counts\":{\"do\":" << kDoCount
                 << ",\"di\":" << kDiCount
                 << ",\"ad\":" << kAdCount
                 << "},\"do\":" << BuildShortArrayJson(context.doStatus.data(), context.doStatus.size())
                 << ",\"do_f\":" << BuildFloatArrayJson(context.doStatusF.data(), context.doStatusF.size())
                 << ",\"di\":" << BuildByteArrayJson(context.diStatus.data(), context.diStatus.size())
                 << ",\"ad\":" << BuildShortArrayJson(context.adStatus.data(), context.adStatus.size())
                 << "}";
        return snapshot.str();
    }

    std::string BuildSnapshotJson(const DeviceContext &context)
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
                 << "},\"array\":{\"simulation\":true,\"managed\":" << (context.arrayManaged ? "true" : "false")
                 << ",\"enabled\":" << (context.arrayEnabled ? "true" : "false")
                 << ",\"frames\":" << context.arrayFrames
                 << ",\"dmx_slots\":" << BuildByteArrayJson(context.arrayDmxOutput.data() + 1, 512)
                 << "},\"motion\":{\"enabled\":" << (context.motionEnabled ? "true" : "false")
                 << ",\"emergency\":" << (context.emergencyStop ? "true" : "false")
                 << ",\"alarm\":" << (context.alarmActive ? "true" : "false")
                 << ",\"fault\":" << (context.faultActive ? "true" : "false")
                 << ",\"pitch\":" << context.doStatus[kChannelPitch]
                 << ",\"yaw\":" << context.doStatus[kChannelYaw]
                 << ",\"roll\":" << context.doStatus[kChannelRoll]
                 << ",\"x\":" << context.doStatus[kChannelX]
                 << ",\"y\":" << context.doStatus[kChannelY]
                 << ",\"z\":" << context.doStatus[kChannelZ]
                 << ",\"angle\":" << context.doStatus[kChannelAngle]
                 << ",\"speed_level\":" << context.doStatus[kChannelSpeedLevel]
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
        for (auto &contextPair : g_contexts)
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

    std::string BuildCapabilitiesJson(const DeviceContext &context)
    {
        std::ostringstream capabilities;
        capabilities << "{"
                     << "\"plugin_name\":\"Simulator\","
                     << "\"protocol_version\":\"simulator-core-v1,motion-channel-v1\","
                     << "\"preset\":\"motion\","
                     << "\"supports_generic_io\":true,"
                     << "\"array_output\":{\"simulation\":true,\"dmx_slots\":512,\"scalar_slots\":255,\"managed_protocol\":1,\"feedback\":\"simulated\"},"
                     << "\"io_counts\":{\"do\":" << kDoCount << ",\"di\":" << kDiCount << ",\"ad\":" << kAdCount << "},"
                     << "\"supports_io_snapshot\":true,"
                     << "\"supports_io_write\":[\"do\",\"di\",\"ad\"],"
                     << "\"supports_core_motion\":true,"
                     << "\"supports_motion_axes\":[\"pitch\",\"yaw\",\"roll\",\"x\",\"y\",\"z\",\"angle\"],"
                     << "\"supports_common_controls\":[\"reset\",\"emergency_stop\",\"motion_enable\",\"speed_level\"],"
                     << "\"supports_effect_channels\":[\"water\",\"snow\",\"wind\",\"fog\",\"hot\",\"light\",\"vibrate\"],"
                     << "\"supports_mech_channels\":[\"seat_belt.lock\",\"lap_bar.down\",\"lap_bar.up\",\"door.open\",\"door.close\",\"carrier.to_presentation\",\"carrier.to_parked\",\"carrier.hold\"],"
                     << "\"supports_di_channels\":[\"system_ready\",\"motion_enabled\",\"effect_enabled\",\"emergency_active\",\"alarm_active\",\"fault_active\",\"seat_belt_locked\",\"lap_bar_down_done\",\"lap_bar_up_done\",\"door_opened\",\"door_closed\",\"door_opening\",\"door_closing\",\"mech_moving\",\"interlock_ok\",\"carrier_at_presentation\",\"carrier_at_parked\",\"carrier_moving_to_presentation\",\"carrier_moving_to_parked\",\"carrier_holding\"],"
                     << "\"supports_ad_channels\":[\"door_position_percent\",\"door_angle\",\"lap_bar_position_percent\",\"carrier_position_percent\",\"water_level\",\"wind_level\",\"fog_level\",\"hot_level\",\"vibrate_level\"],"
                     << "\"supports_event_feedback\":true,"
                     << "\"supports_rpc\":true,"
                     << "\"ui\":{\"embedded_enabled\":" << (context.config.embeddedUiEnabled ? "true" : "false")
                     << ",\"web_enabled\":" << (context.config.webEnabled ? "true" : "false")
                     << ",\"web_port\":" << context.config.webPort
                     << ",\"web_endpoint\":\"http://127.0.0.1:" << context.config.webPort << "/\""
                     << ",\"web_auto_open\":\"" << ioui::EscapeJsonString(context.config.webAutoOpen) << "\"},"
                     << "\"motion\":{"
                     << "\"profile\":\"motion-platform-v1\","
                     << "\"euler_order\":\"YXZ\","
                     << "\"mm_per_unit\":" << context.config.mmPerUnit << ","
                     // 注意: 这里用 \uXXXX ASCII 转义, 而不是直接写中文。
                     // 插件源文件按代码页 936 编译时, 中文字面量会落成 GBK 字节 → 产出非法 UTF-8,
                     // 宿主 nlohmann::json::parse 会抛 parse_error.316 并丢弃整个 capabilities 包
                     // (曾导致量程/能力读取全线静默失败)。转义后输出纯 ASCII, 任何解析器都接受。
                     << "\"angle_signs\":{\"pitch\":\"+\\u62AC\\u5934\",\"yaw\":\"+\\u5DE6\\u8F6C\",\"roll\":\"+\\u53F3\\u4FA7\\u4E0B\\u6C89\"},"
                     << "\"offset_signs\":{\"x\":\"+\\u5411\\u53F3\",\"y\":\"+\\u5411\\u524D\",\"z\":\"+\\u4E0A\\u5347\"},"
                     << "\"travel\":{\"pitch_deg\":" << context.config.travelPitchDeg
                     << ",\"yaw_deg\":" << context.config.travelYawDeg
                     << ",\"roll_deg\":" << context.config.travelRollDeg
                     << ",\"x_mm\":" << context.config.travelXMm
                     << ",\"y_mm\":" << context.config.travelYMm
                     << ",\"z_mm\":" << context.config.travelZMm
                     << ",\"angle_deg\":" << context.config.travelAngleDeg << "},"
                     << "\"leg\":{\"stroke_min_mm\":" << context.config.legStrokeMinMm << ",\"stroke_max_mm\":" << context.config.legStrokeMaxMm << "},"
                     << "\"pose_source\":\"command\","
                     // 最大变化速率 (归一化单位/秒): 宿主在**实播路径**据此限速, 防止命令出过猛跳变。
                     // 与 C++ MotionPlayer::SafetyGuard 的 maxRatePerSecond 同义 (默认 5.0),
                     // 但那份只存在于没人调用的原生 Tick 里, 这里声明出来让实播路径真正执行。
                     // 整 5.0 = 归一化全量程约 0.2 秒; 未声明该字段的宿主/插件行为不变。
                     << "\"max_rate_per_second\":5.0,"
                     << "\"effect_confirm_ms\":" << context.config.effectConfirmMs << ","
                     << "\"channels\":{\"duration_ms\":0,\"pitch\":1,\"yaw\":2,\"roll\":3,\"x\":4,\"y\":5,\"z\":6,\"angle\":7,\"speed_level\":8,\"reset\":9,\"emergency_stop\":10,\"motion_enable\":11},"
                     // 通道工程量程：设备自己声明「归一化 0..1 映射到哪个工程量区间」，
                     // 供 IOStudio 动作编排把归一化关键帧换算成工程量后下发（三级解析的第②层）。
                     // 数值直接取自本插件的 travel 配置，因此与三维视图的软限位同源，
                     // 不需要再额外维护一份量程表；动作文件保持设备无关。
                     << "\"channel_range\":["
                     << "{\"channel\":\"OAxis_01\",\"min\":" << -static_cast<double>(context.config.travelPitchDeg) << ",\"max\":" << static_cast<double>(context.config.travelPitchDeg) << ",\"unit\":\"deg\"},"
                     << "{\"channel\":\"OAxis_02\",\"min\":" << -static_cast<double>(context.config.travelYawDeg) << ",\"max\":" << static_cast<double>(context.config.travelYawDeg) << ",\"unit\":\"deg\"},"
                     << "{\"channel\":\"OAxis_03\",\"min\":" << -static_cast<double>(context.config.travelRollDeg) << ",\"max\":" << static_cast<double>(context.config.travelRollDeg) << ",\"unit\":\"deg\"},"
                     << "{\"channel\":\"OAxis_04\",\"min\":" << -static_cast<double>(context.config.travelXMm) << ",\"max\":" << static_cast<double>(context.config.travelXMm) << ",\"unit\":\"mm\"},"
                     << "{\"channel\":\"OAxis_05\",\"min\":" << -static_cast<double>(context.config.travelYMm) << ",\"max\":" << static_cast<double>(context.config.travelYMm) << ",\"unit\":\"mm\"},"
                     << "{\"channel\":\"OAxis_06\",\"min\":" << -static_cast<double>(context.config.travelZMm) << ",\"max\":" << static_cast<double>(context.config.travelZMm) << ",\"unit\":\"mm\"},"
                     << "{\"channel\":\"OAxis_07\",\"min\":" << -static_cast<double>(context.config.travelAngleDeg) << ",\"max\":" << static_cast<double>(context.config.travelAngleDeg) << ",\"unit\":\"deg\"},"
                     << "{\"channel\":\"OAxis_16\",\"min\":0,\"max\":1,\"unit\":\"bool\"},"
                     << "{\"channel\":\"OAxis_17\",\"min\":0,\"max\":1,\"unit\":\"bool\"},"
                     << "{\"channel\":\"OAxis_18\",\"min\":0,\"max\":1,\"unit\":\"bool\"},"
                     << "{\"channel\":\"OAxis_19\",\"min\":0,\"max\":1,\"unit\":\"bool\"},"
                     << "{\"channel\":\"OAxis_20\",\"min\":0,\"max\":1,\"unit\":\"bool\"},"
                     << "{\"channel\":\"OAxis_21\",\"min\":0,\"max\":1,\"unit\":\"bool\"},"
                     << "{\"channel\":\"OAxis_22\",\"min\":0,\"max\":1,\"unit\":\"bool\"}"
                     // channel_range 是 motion 对象的最后一个成员 —— 这里不能有逗号,
                     // 否则产生 "...}],}" (数组结束后的尾随逗号) → 非法 JSON,
                     // 宿主 nlohmann::json::parse 直接抛 parse_error.101 丢弃整包。
                     << "]"
                     << "},"
                     << "\"channels\":["
                     << "{\"name\":\"simulator.command\",\"direction\":\"host_to_plugin\",\"contentType\":\"text/plain\",\"mode\":\"command\"},"
                     << "{\"name\":\"simulator.snapshot\",\"direction\":\"plugin_to_host\",\"contentType\":\"application/json\",\"mode\":\"message\"},"
                     << "{\"name\":\"simulator.io.snapshot\",\"direction\":\"plugin_to_host\",\"contentType\":\"application/json\",\"mode\":\"message\"},"
                     << "{\"name\":\"array.snapshot\",\"direction\":\"bidirectional\",\"contentType\":\"application/json\",\"mode\":\"request\"},"
                     << "{\"name\":\"_event\",\"direction\":\"plugin_to_host\",\"contentType\":\"application/json\",\"mode\":\"event\"},"
                     << "{\"name\":\"_capabilities\",\"direction\":\"bidirectional\",\"contentType\":\"application/json\",\"mode\":\"request\"},"
                     << "{\"name\":\"_rpc.req\",\"direction\":\"host_to_plugin\",\"contentType\":\"application/json\",\"mode\":\"request\"},"
                     << "{\"name\":\"_rpc.res\",\"direction\":\"plugin_to_host\",\"contentType\":\"application/json\",\"mode\":\"response\"}"
                     << "]}";
        return capabilities.str();
    }

    std::string ReadTextFile(const std::string &filePath)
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

    std::string NormalizeStaticPath(const std::string &requestPath)
    {
        std::string relativePath = requestPath == "/" ? "index.html" : requestPath.substr(1);
        std::replace(relativePath.begin(), relativePath.end(), '/', PathSeparator());
        if (relativePath.find("..") != std::string::npos || relativePath.find(':') != std::string::npos)
        {
            return std::string();
        }
        return relativePath;
    }

    std::string ContentTypeForPath(const std::string &path)
    {
        const auto dot = path.find_last_of('.');
        const std::string ext = dot == std::string::npos ? std::string() : path.substr(dot + 1);
        if (ext == "html")
            return "text/html; charset=utf-8";
        if (ext == "css")
            return "text/css; charset=utf-8";
        if (ext == "js")
            return "application/javascript; charset=utf-8";
        if (ext == "json")
            return "application/json; charset=utf-8";
        return "text/plain; charset=utf-8";
    }

    std::string BuildHttpResponse(int statusCode, const std::string &statusText, const std::string &contentType, const std::string &body)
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

    bool ParseDeviceIndexSegment(const std::string &path, size_t prefixLength, uint8 &deviceIndex, std::string &remainder)
    {
        const size_t nextSlash = path.find('/', prefixLength);
        const std::string indexText = nextSlash == std::string::npos ? path.substr(prefixLength) : path.substr(prefixLength, nextSlash - prefixLength);
        if (indexText.empty() || !std::all_of(indexText.begin(), indexText.end(), [](unsigned char ch)
                                              { return std::isdigit(ch) != 0; }))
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

    bool ParseIoWritePath(const std::string &remainder, std::string &kind, size_t &channelIndex, int &value)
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

        char *channelEnd = nullptr;
        char *valueEnd = nullptr;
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

    bool IsValidIoChannel(const std::string &kind, size_t channelIndex)
    {
        if (kind == "do")
            return channelIndex < kDoCount;
        if (kind == "di")
            return channelIndex < kDiCount;
        if (kind == "ad")
            return channelIndex < kAdCount;
        return false;
    }

    std::vector<PendingEvent> SetIoValueLocked(DeviceContext &context, const std::string &kind, size_t channelIndex, int value)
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
            // Web/manual writes must update the same high-precision mirror consumed by 3D.
            context.doStatusF[channelIndex] = static_cast<float>(nextStatus[channelIndex]);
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
        events.push_back({"simulator.io.changed", payload.str()});
        return events;
    }

    std::string HandleApiRequest(const std::string &method, const std::string &path)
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

        // 命令名同时接受 snake_case 与 kebab-case，避免 WebSocket 与 HTTP 两条链路命名不一致。
        std::string commandKey = remainder;
        if (commandKey.rfind("commands/", 0) == 0)
        {
            std::replace(commandKey.begin(), commandKey.end(), '_', '-');
        }

        if (method == "GET" && remainder == "snapshot")
        {
            std::string body;
            const int result = WithContext(deviceIndex, [&body](DeviceContext &context) -> int
                                           {
                std::lock_guard<std::mutex> lock(context.mutex);
                body = BuildSnapshotJson(context);
                return 1; });
            return result ? BuildHttpResponse(200, "OK", "application/json; charset=utf-8", body)
                          : BuildHttpResponse(404, "Not Found", "application/json; charset=utf-8", "{\"error\":\"device_not_found\"}");
        }

        if (method == "GET" && remainder == "io")
        {
            std::string body;
            const int result = WithContext(deviceIndex, [&body](DeviceContext &context) -> int
                                           {
                std::lock_guard<std::mutex> lock(context.mutex);
                body = BuildIoSnapshotJson(context);
                return 1; });
            return result ? BuildHttpResponse(200, "OK", "application/json; charset=utf-8", body)
                          : BuildHttpResponse(404, "Not Found", "application/json; charset=utf-8", "{\"error\":\"device_not_found\"}");
        }

        if (method == "GET" && remainder == "capabilities")
        {
            std::string body;
            const int result = WithContext(deviceIndex, [&body](DeviceContext &context) -> int
                                           {
                std::lock_guard<std::mutex> lock(context.mutex);
                body = BuildCapabilitiesJson(context);
                return 1; });
            return result ? BuildHttpResponse(200, "OK", "application/json; charset=utf-8", body)
                          : BuildHttpResponse(404, "Not Found", "application/json; charset=utf-8", "{\"error\":\"device_not_found\"}");
        }

        if (method == "POST" && (commandKey == "commands/open" || commandKey == "commands/close" || commandKey == "commands/reset" || commandKey == "commands/lapbar-down" || commandKey == "commands/lapbar-up" || commandKey == "commands/carrier-presentation" || commandKey == "commands/carrier-parked" || commandKey == "commands/carrier-hold" || commandKey == "commands/alarm-raise" || commandKey == "commands/alarm-clear" || commandKey == "commands/fault-raise" || commandKey == "commands/fault-clear"))
        {
            const int result = WithContext(deviceIndex, [deviceIndex, &commandKey](DeviceContext &context) -> int
                                           {
                if (commandKey == "commands/reset")
                {
                    {
                        std::lock_guard<std::mutex> lock(context.mutex);
                        ResetStateLocked(context);
                    }
                    return context.channelBinding.DispatchEventJson(deviceIndex, "simulator.reset", "{\"source\":\"web\"}") || 1;
                }

                if (commandKey == "commands/alarm-raise" || commandKey == "commands/alarm-clear" || commandKey == "commands/fault-raise" || commandKey == "commands/fault-clear")
                {
                    const bool isFault = commandKey.find("fault") != std::string::npos;
                    const bool active = commandKey.find("raise") != std::string::npos;
                    std::vector<PendingEvent> events;
                    {
                        std::lock_guard<std::mutex> lock(context.mutex);
                        events = SetSafetyFlagLocked(context, isFault ? "fault" : "alarm", active);
                    }
                    DispatchEvents(deviceIndex, context.channelBinding, events);
                    return 1;
                }

                if (commandKey == "commands/lapbar-down" || commandKey == "commands/lapbar-up")
                {
                    const bool down = commandKey == "commands/lapbar-down";
                    {
                        std::lock_guard<std::mutex> lock(context.mutex);
                        ApplyLapBarCommandLocked(context, down ? LapBarCommand::Down : LapBarCommand::Up);
                    }
                    return context.channelBinding.DispatchEventJson(deviceIndex, "motion.lap_bar.command", down ? "{\"command\":\"down\",\"source\":\"web\"}" : "{\"command\":\"up\",\"source\":\"web\"}") || 1;
                }

                if (commandKey == "commands/carrier-presentation" || commandKey == "commands/carrier-parked" || commandKey == "commands/carrier-hold")
                {
                    const CarrierCommand command = commandKey == "commands/carrier-presentation"
                        ? CarrierCommand::ToPresentation
                        : (commandKey == "commands/carrier-parked" ? CarrierCommand::ToParked : CarrierCommand::Hold);
                    const char* payload = commandKey == "commands/carrier-presentation"
                        ? "{\"command\":\"to_presentation\",\"source\":\"web\"}"
                        : (commandKey == "commands/carrier-parked" ? "{\"command\":\"to_parked\",\"source\":\"web\"}" : "{\"command\":\"hold\",\"source\":\"web\"}");
                    {
                        std::lock_guard<std::mutex> lock(context.mutex);
                        ApplyCarrierCommandLocked(context, command);
                    }
                    return context.channelBinding.DispatchEventJson(deviceIndex, "carrier.position.command", payload) || 1;
                }

                const bool open = commandKey == "commands/open";
                {
                    std::lock_guard<std::mutex> lock(context.mutex);
                    ApplyDoorCommandLocked(context, open ? DoorCommand::Open : DoorCommand::Close);
                }
                return context.channelBinding.DispatchEventJson(deviceIndex, "motion.door.command", open ? "{\"command\":\"open\",\"source\":\"web\"}" : "{\"command\":\"close\",\"source\":\"web\"}") || 1; });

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

            const int result = WithContext(deviceIndex, [deviceIndex, &ioKind, ioChannel, ioValue](DeviceContext &context) -> int
                                           {
                std::vector<PendingEvent> events;
                {
                    std::lock_guard<std::mutex> lock(context.mutex);
                    events = SetIoValueLocked(context, ioKind, ioChannel, ioValue);
                }
                DispatchEvents(deviceIndex, context.channelBinding, events);
                return 1; });

            return result ? BuildHttpResponse(200, "OK", "application/json; charset=utf-8", "{\"accepted\":true}")
                          : BuildHttpResponse(404, "Not Found", "application/json; charset=utf-8", "{\"error\":\"device_not_found\"}");
        }

        return BuildHttpResponse(404, "Not Found", "application/json; charset=utf-8", "{\"error\":\"not_found\"}");
    }

    std::string HandleHttpRequest(const std::string &request)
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

    bool SendAll(SOCKET clientSocket, const std::string &response)
    {
        const char *data = response.data();
        int remaining = static_cast<int>(response.size());
        // WebSocket 客户端 socket 为非阻塞：对端读取较慢时 send 会返回
        // WSAEWOULDBLOCK / EWOULDBLOCK。这属于背压而非断线，不能直接判失败，
        // 否则页面稍一卡顿就会被服务端主动掐断 WebSocket，前端只能回退到轮询。
        // 这里等待可写并重试，最多容忍 2s；超时才视为对端失联。
        const long long deadlineMs = NowSteadyMs() + 2000;
        while (remaining > 0)
        {
            const int sent = send(clientSocket, data, remaining, 0);
            if (sent > 0)
            {
                data += sent;
                remaining -= sent;
                continue;
            }

            bool wouldBlock = false;
#if IOUI_PLATFORM_WINDOWS
            wouldBlock = (sent == SOCKET_ERROR) && (WSAGetLastError() == WSAEWOULDBLOCK);
#else
            wouldBlock = (sent == SOCKET_ERROR) && LastSocketWouldBlock();
#endif
            if (!wouldBlock || NowSteadyMs() >= deadlineMs)
            {
                return false;
            }

            fd_set writeSet;
            FD_ZERO(&writeSet);
            FD_SET(clientSocket, &writeSet);
            timeval timeout = {};
            timeout.tv_usec = 20000;
#if IOUI_PLATFORM_WINDOWS
            const int ready = select(0, nullptr, &writeSet, nullptr, &timeout);
#else
            const int ready = select(clientSocket + 1, nullptr, &writeSet, nullptr, &timeout);
#endif
            if (ready < 0)
            {
                return false;
            }
        }
        return true;
    }

    bool ParseHttpRequestLine(const std::string &request, std::string &method, std::string &path)
    {
        std::istringstream stream(request);
        std::string version;
        stream >> method >> path >> version;
        return !method.empty() && !path.empty();
    }

    bool TryParseEventPath(const std::string &method, const std::string &path, uint8 &deviceIndex)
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

    bool TryParseWebSocketPath(const std::string &method, const std::string &path, uint8 &deviceIndex)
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

    bool SendWebSocketText(SOCKET clientSocket, const std::string &text)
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

    bool TryReceiveWebSocketText(SOCKET clientSocket, std::string &text, bool &closed)
    {
        closed = false;
        BYTE header[2] = {0};
        const int headerBytes = recv(clientSocket, reinterpret_cast<char *>(header), 2, 0);
        if (headerBytes == SOCKET_ERROR)
        {
#if IOUI_PLATFORM_WINDOWS
            const int error = WSAGetLastError();
            return error == WSAEWOULDBLOCK ? false : (closed = true, false);
#else
            return LastSocketWouldBlock() ? false : (closed = true, false);
#endif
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
            BYTE extended[2] = {0};
            if (recv(clientSocket, reinterpret_cast<char *>(extended), 2, 0) != 2)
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

        BYTE mask[4] = {0};
        if (masked && recv(clientSocket, reinterpret_cast<char *>(mask), 4, 0) != 4)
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

    std::string BuildWebSocketMessage(const char *type, uint8 deviceIndex, const std::string &payload)
    {
        std::ostringstream message;
        message << "{\"type\":\"" << type << "\",\"device_index\":" << static_cast<int>(deviceIndex)
                << ",\"payload\":" << payload << "}";
        return message.str();
    }

    void HandleWebSocketCommand(uint8 deviceIndex, const std::string &message)
    {
        const std::string type = ExtractJsonStringField(message, "type");
        if (type == "io.set")
        {
            const std::string kind = ExtractJsonStringField(message, "kind");
            int channel = -1;
            int value = 0;
            if (!ExtractJsonIntField(message, "channel", channel) || !ExtractJsonIntField(message, "value", value) || channel < 0 || !IsValidIoChannel(kind, static_cast<size_t>(channel)))
            {
                return;
            }

            WithContext(deviceIndex, [deviceIndex, &kind, channel, value](DeviceContext &context) -> int
                        {
                std::vector<PendingEvent> events;
                {
                    std::lock_guard<std::mutex> lock(context.mutex);
                    events = SetIoValueLocked(context, kind, static_cast<size_t>(channel), value);
                }
                DispatchEvents(deviceIndex, context.channelBinding, events);
                return 1; });
        }
        else if (type == "command")
        {
            std::string name = ExtractJsonStringField(message, "name");
            // 统一为 snake_case，兼容 door.open / door-open 等写法。
            std::replace(name.begin(), name.end(), '-', '_');
            std::replace(name.begin(), name.end(), '.', '_');
            WithContext(deviceIndex, [deviceIndex, &name](DeviceContext &context) -> int
                        {
                if (name == "reset")
                {
                    {
                        std::lock_guard<std::mutex> lock(context.mutex);
                        ResetStateLocked(context);
                    }
                    return context.channelBinding.DispatchEventJson(deviceIndex, "simulator.reset", "{\"source\":\"websocket\"}") || 1;
                }

                if (name == "alarm_raise" || name == "alarm_clear" || name == "fault_raise" || name == "fault_clear")
                {
                    const bool isFault = name.rfind("fault", 0) == 0;
                    const bool active = name.find("raise") != std::string::npos;
                    std::vector<PendingEvent> events;
                    {
                        std::lock_guard<std::mutex> lock(context.mutex);
                        events = SetSafetyFlagLocked(context, isFault ? "fault" : "alarm", active);
                    }
                    DispatchEvents(deviceIndex, context.channelBinding, events);
                    return 1;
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
                return 0; });
        }
    }

    void HandleWebSocketClient(SOCKET clientSocket, const std::string &request, uint8 deviceIndex)    {
        const std::string key = ExtractHttpHeader(request, "Sec-WebSocket-Key");
        const std::string acceptKey = BuildWebSocketAcceptKey(key);
        if (acceptKey.empty() || !SendAll(clientSocket, BuildWebSocketHandshakeResponse(acceptKey)))
        {
            shutdown(clientSocket, SD_BOTH);
            closesocket(clientSocket);
            return;
        }

#if IOUI_PLATFORM_WINDOWS
        u_long nonBlocking = 1;
        ioctlsocket(clientSocket, FIONBIO, &nonBlocking);
#else
        SetSocketNonBlocking(clientSocket);
#endif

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
            const int exists = WithContext(deviceIndex, [&snapshot, &capabilities](DeviceContext &context) -> int
                                           {
                std::lock_guard<std::mutex> lock(context.mutex);
                snapshot = BuildSnapshotJson(context);
                capabilities = BuildCapabilitiesJson(context);
                return 1; });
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

            std::this_thread::sleep_for(std::chrono::milliseconds(kWebPushIntervalMs));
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
            const int exists = WithContext(deviceIndex, [&snapshot, &capabilities](DeviceContext &context) -> int
                                           {
                std::lock_guard<std::mutex> lock(context.mutex);
                snapshot = BuildSnapshotJson(context);
                capabilities = BuildCapabilitiesJson(context);
                return 1; });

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

            std::this_thread::sleep_for(std::chrono::milliseconds(kWebPushIntervalMs));
        }

        shutdown(clientSocket, SD_BOTH);
        closesocket(clientSocket);
    }

    void HandleHttpClient(SOCKET clientSocket)
    {
        char buffer[8192] = {0};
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
        SIMULATOR_LOGI("WebServerLoop starting port=%d", port);
#if IOUI_PLATFORM_WINDOWS
        WSADATA wsaData = {};
        if (WSAStartup(MAKEWORD(2, 2), &wsaData) != 0)
        {
            g_webServer.running.store(false);
            return;
        }
#endif

        SOCKET listenSocket = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (listenSocket == INVALID_SOCKET)
        {
            SIMULATOR_LOGE("WebServerLoop socket failed errno=%d", errno);
#if IOUI_PLATFORM_WINDOWS
            WSACleanup();
#endif
            g_webServer.running.store(false);
            return;
        }

        int reuse = 1;
        setsockopt(listenSocket, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char *>(&reuse), sizeof(reuse));

        sockaddr_in service = {};
        service.sin_family = AF_INET;
        service.sin_port = htons(static_cast<u_short>(port));
#if IOUI_PLATFORM_WINDOWS
        inet_pton(AF_INET, "127.0.0.1", &service.sin_addr);
#else
        inet_pton(AF_INET, "0.0.0.0", &service.sin_addr);
#endif

        if (bind(listenSocket, reinterpret_cast<SOCKADDR *>(&service), sizeof(service)) == SOCKET_ERROR)
        {
            SIMULATOR_LOGE("WebServerLoop bind failed port=%d errno=%d", port, errno);
            closesocket(listenSocket);
#if IOUI_PLATFORM_WINDOWS
            WSACleanup();
#endif
            g_webServer.running.store(false);
            return;
        }

        if (listen(listenSocket, SOMAXCONN) == SOCKET_ERROR)
        {
            SIMULATOR_LOGE("WebServerLoop listen failed port=%d errno=%d", port, errno);
            closesocket(listenSocket);
#if IOUI_PLATFORM_WINDOWS
            WSACleanup();
#endif
            g_webServer.running.store(false);
            return;
        }

        {
            std::lock_guard<std::mutex> lock(g_webServerMutex);
            g_webServer.listenSocket = listenSocket;
        }
        SIMULATOR_LOGI("WebServerLoop listening port=%d", port);

        while (g_webServer.running.load())
        {
            fd_set readSet;
            FD_ZERO(&readSet);
            FD_SET(listenSocket, &readSet);
            timeval timeout = {};
            timeout.tv_sec = 0;
            timeout.tv_usec = 250000;
#if IOUI_PLATFORM_WINDOWS
            const int ready = select(0, &readSet, nullptr, nullptr, &timeout);
#else
            const int ready = select(listenSocket + 1, &readSet, nullptr, nullptr, &timeout);
#endif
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
#if IOUI_PLATFORM_WINDOWS
        WSACleanup();
#endif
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
        for (const auto &contextPair : g_contexts)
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

    void ResetStateLocked(DeviceContext &context)
    {
        context.doStatus.fill(0);
        context.diStatus.fill(0);
        context.adStatus.fill(0);
        context.effectStatus.fill(0);
        context.effectCommand.fill(0);
        context.effectStart.fill(0);
        context.effectChanging.fill(false);
        context.effectChangedMs.fill(0);
        context.motionEnabled = true;
        context.emergencyStop = false;
        context.alarmActive = false;
        context.faultActive = false;
        // DO[11] 运动使能默认置位，保证 DO 命令与 DI[1] 反馈一致（旧实现 DI[1] 恒为 1）。
        context.doStatus[kChannelMotionEnable] = 1;
        context.diStatus[kDiSystemReady] = 1;
        context.diStatus[kDiMotionEnabled] = 1;
        context.diStatus[kDiEffectEnabled] = 1;
        context.diStatus[kDiEmergencyActive] = 0;
        context.diStatus[kDiAlarmActive] = 0;
        context.diStatus[kDiFaultActive] = 0;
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
        UpdateEffectsLocked(context, true);
        // Motion reset preserves DMX ownership, staged/output frames and counters.
        // Synchronize floats after all legacy defaults (including motion-enable).
        for (size_t index = 0; index < kDoCount; ++index)
        {
            context.doStatusF[index] = static_cast<float>(context.doStatus[index]);
        }
    }

    void StartDoorMotionLocked(DeviceContext &context, int targetPercent)
    {
        if (context.emergencyStop || !context.motionEnabled)
        {
            return;
        }
        const int currentPercent = context.adStatus[kAdDoorPositionPercent];
        const int clampedTarget = std::max(0, std::min(100, targetPercent));
        context.doorMoving = currentPercent != clampedTarget;
        context.doorOpened = clampedTarget >= 100 && !context.doorMoving;
        context.doorStartPercent = currentPercent;
        context.doorTargetPercent = clampedTarget;
        context.doorStartedMs = NowSteadyMs();
        SetDoorFeedbackLocked(context, currentPercent, context.doorMoving, clampedTarget);
    }

    void ApplyDoorCommandLocked(DeviceContext &context, DoorCommand command)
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

    void StartLapBarMotionLocked(DeviceContext &context, int targetPercent)
    {
        if (context.emergencyStop || !context.motionEnabled)
        {
            return;
        }
        const int currentPercent = context.adStatus[kAdLapBarPositionPercent];
        const int clampedTarget = std::max(0, std::min(100, targetPercent));
        context.lapBarMoving = currentPercent != clampedTarget;
        context.lapBarLocked = clampedTarget >= 100 && !context.lapBarMoving;
        context.lapBarStartPercent = currentPercent;
        context.lapBarTargetPercent = clampedTarget;
        context.lapBarStartedMs = NowSteadyMs();
        SetLapBarFeedbackLocked(context, currentPercent, context.lapBarMoving, clampedTarget);
    }

    void ApplyLapBarCommandLocked(DeviceContext &context, LapBarCommand command)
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

    void StartCarrierMotionLocked(DeviceContext &context, int targetPercent)
    {
        if (context.emergencyStop || !context.motionEnabled)
        {
            return;
        }
        const int currentPercent = context.adStatus[kAdCarrierPositionPercent];
        const int clampedTarget = std::max(0, std::min(100, targetPercent));
        context.carrierMoving = currentPercent != clampedTarget;
        context.carrierHolding = false;
        context.carrierStartPercent = currentPercent;
        context.carrierTargetPercent = clampedTarget;
        context.carrierStartedMs = NowSteadyMs();
        SetCarrierFeedbackLocked(context, currentPercent, context.carrierMoving, clampedTarget, false);
    }

    void ApplyCarrierCommandLocked(DeviceContext &context, CarrierCommand command)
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

    std::vector<PendingEvent> ApplyDoStatusLocked(DeviceContext &context, const short *inputStatus, size_t inputCount)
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
            events.push_back({"simulator.reset", "{\"source\":\"do\"}"});
            return events;
        }

        // 急停：上升沿进入急停并冻结机构，下降沿解除（运动使能需由 DO[11] 重新建立）。
        const bool emergencyRequested = context.doStatus[kChannelEmergencyStop] != 0;
        if (emergencyRequested && !context.emergencyStop)
        {
            context.emergencyStop = true;
            context.motionEnabled = false;
            context.diStatus[kDiEmergencyActive] = 1;
            context.diStatus[kDiMotionEnabled] = 0;
            FreezeMechanismsLocked(context);
            events.push_back({"motion.emergency_stop", "{\"active\":true,\"source\":\"do\"}"});
        }
        else if (!emergencyRequested && context.emergencyStop)
        {
            context.emergencyStop = false;
            context.diStatus[kDiEmergencyActive] = 0;
            events.push_back({"motion.emergency_stop", "{\"active\":false,\"source\":\"do\"}"});
        }

        // 运动使能：DO[11] 与 DI[1] 保持一致（旧实现 DI[1] 恒为 1，属伪反馈）。
        const bool enableRequested = context.doStatus[kChannelMotionEnable] != 0;
        if (enableRequested != context.motionEnabled && !context.emergencyStop)
        {
            context.motionEnabled = enableRequested;
            context.diStatus[kDiMotionEnabled] = enableRequested ? 1 : 0;
            if (!enableRequested)
            {
                FreezeMechanismsLocked(context);
            }
            std::ostringstream enablePayload;
            enablePayload << "{\"enabled\":" << (enableRequested ? "true" : "false") << ",\"source\":\"do\"}";
            events.push_back({"motion.enable.changed", enablePayload.str()});
        }

        // 特效：DO[16..22] 是命令，DI[16..22]/AD[32..38] 是经确认延迟后的实际状态。
        for (size_t effectIndex = 0; effectIndex < kEffectCount; ++effectIndex)
        {
            context.effectCommand[effectIndex] = context.doStatus[kChannelEffectBase + effectIndex] != 0 ? 1 : 0;
        }
        {
            std::vector<PendingEvent> effectEvents = UpdateEffectsLocked(context, false);
            events.insert(events.end(), effectEvents.begin(), effectEvents.end());
        }

        if ((context.doStatus[kChannelSeatBeltLock] != 0 && previousStatus[kChannelSeatBeltLock] == 0) || (context.doStatus[kChannelLapBarDown] != 0 && previousStatus[kChannelLapBarDown] == 0))
        {
            ApplyLapBarCommandLocked(context, LapBarCommand::Down);
            events.push_back({"motion.lap_bar.command", "{\"command\":\"down\",\"source\":\"do\"}"});
        }
        else if (context.doStatus[kChannelLapBarUp] != 0 && previousStatus[kChannelLapBarUp] == 0)
        {
            ApplyLapBarCommandLocked(context, LapBarCommand::Up);
            events.push_back({"motion.lap_bar.command", "{\"command\":\"up\",\"source\":\"do\"}"});
        }

        if (context.doStatus[kChannelCarrierToPresentation] != 0 && previousStatus[kChannelCarrierToPresentation] == 0)
        {
            ApplyCarrierCommandLocked(context, CarrierCommand::ToPresentation);
            events.push_back({"carrier.position.command", "{\"command\":\"to_presentation\",\"source\":\"do\"}"});
        }
        else if (context.doStatus[kChannelCarrierToParked] != 0 && previousStatus[kChannelCarrierToParked] == 0)
        {
            ApplyCarrierCommandLocked(context, CarrierCommand::ToParked);
            events.push_back({"carrier.position.command", "{\"command\":\"to_parked\",\"source\":\"do\"}"});
        }
        else if (context.doStatus[kChannelCarrierHold] != 0 && previousStatus[kChannelCarrierHold] == 0)
        {
            ApplyCarrierCommandLocked(context, CarrierCommand::Hold);
            events.push_back({"carrier.position.command", "{\"command\":\"hold\",\"source\":\"do\"}"});
        }

        if (context.doStatus[kChannelDoorOpen] != 0 && previousStatus[kChannelDoorOpen] == 0)
        {
            ApplyDoorCommandLocked(context, DoorCommand::Open);
            events.push_back({"motion.door.command", "{\"command\":\"open\",\"source\":\"do\"}"});
        }
        else if (context.doStatus[kChannelDoorClose] != 0 && previousStatus[kChannelDoorClose] == 0)
        {
            ApplyDoorCommandLocked(context, DoorCommand::Close);
            events.push_back({"motion.door.command", "{\"command\":\"close\",\"source\":\"do\"}"});
        }

        if (context.doStatus[kChannelPitch] != previousStatus[kChannelPitch] ||
            context.doStatus[kChannelYaw] != previousStatus[kChannelYaw] ||
            context.doStatus[kChannelRoll] != previousStatus[kChannelRoll] ||
            context.doStatus[kChannelX] != previousStatus[kChannelX] ||
            context.doStatus[kChannelY] != previousStatus[kChannelY] ||
            context.doStatus[kChannelZ] != previousStatus[kChannelZ] ||
            context.doStatus[kChannelAngle] != previousStatus[kChannelAngle] ||
            context.doStatus[kChannelSpeedLevel] != previousStatus[kChannelSpeedLevel])
        {
            std::ostringstream payload;
            payload << "{\"pitch\":" << context.doStatus[kChannelPitch]
                    << ",\"yaw\":" << context.doStatus[kChannelYaw]
                    << ",\"roll\":" << context.doStatus[kChannelRoll]
                    << ",\"x\":" << context.doStatus[kChannelX]
                    << ",\"y\":" << context.doStatus[kChannelY]
                    << ",\"z\":" << context.doStatus[kChannelZ]
                    << ",\"angle\":" << context.doStatus[kChannelAngle]
                    << ",\"speed_level\":" << context.doStatus[kChannelSpeedLevel]
                    << ",\"duration_ms\":" << context.doStatus[kChannelDuration]
                    << "}";
            events.push_back({"motion.pose.changed", payload.str()});
        }

        return events;
    }

    std::vector<PendingEvent> TickLocked(DeviceContext &context)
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
                events.push_back({"motion.door.completed", BuildDoorPayloadJson(context)});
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
                events.push_back({"motion.lap_bar.completed", BuildLapBarPayloadJson(context)});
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
                events.push_back({"carrier.position.completed", BuildCarrierPayloadJson(context)});
            }
        }

        // 特效确认过程由时间推进，即使没有新的 DO 写入也能完成。
        {
            std::vector<PendingEvent> effectEvents = UpdateEffectsLocked(context, false);
            events.insert(events.end(), effectEvents.begin(), effectEvents.end());
        }

        return events;
    }

    void DispatchEvents(uint8 deviceIndex, const ioui::PluginChannelBinding &binding, const std::vector<PendingEvent> &events)
    {
        for (const PendingEvent &pendingEvent : events)
        {
            binding.DispatchEventJson(deviceIndex, pendingEvent.name, pendingEvent.payloadJson);
        }
    }

    void WorkerLoop(uint8 deviceIndex)
    {
        while (true)
        {
            DeviceContext *context = nullptr;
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

    int WithContext(uint8 deviceIndex, const std::function<int(DeviceContext &)> &action)
    {
        std::lock_guard<std::mutex> contextsLock(g_contextsMutex);
        auto contextIt = g_contexts.find(deviceIndex);
        if (contextIt == g_contexts.end())
        {
            return 0;
        }
        return action(contextIt->second);
    }

    int HandleRpcRequest(uint8 deviceIndex, DeviceContext &context, const std::string &request)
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
            if (!ExtractJsonIntField(request, "channel", channelIndex) || !ExtractJsonIntField(request, "value", value) || channelIndex < 0 || !IsValidIoChannel(kind, static_cast<size_t>(channelIndex)))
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

        if (topic == "motion.alarm.set" || topic == "simulator.alarm.set" || topic == "motion.fault.set" || topic == "simulator.fault.set")
        {
            const bool isFault = topic.find("fault") != std::string::npos;
            int active = 0;
            if (!ExtractJsonIntField(request, "active", active) && !ExtractJsonIntField(request, "value", active))
            {
                return context.channelBinding.DispatchRpcResponseJson(deviceIndex, requestId, false, std::string(), "invalid_safety_request", "missing active/value");
            }
            std::vector<PendingEvent> events;
            {
                std::lock_guard<std::mutex> lock(context.mutex);
                events = SetSafetyFlagLocked(context, isFault ? "fault" : "alarm", active != 0);
            }
            DispatchEvents(deviceIndex, context.channelBinding, events);
            return context.channelBinding.DispatchRpcResponseJson(deviceIndex, requestId, true, "{\"accepted\":true}");
        }

        return context.channelBinding.DispatchRpcResponseJson(deviceIndex, requestId, false, std::string(), "unsupported_topic", "unsupported simulator rpc topic");
    }

    int HandleCommand(uint8 deviceIndex, DeviceContext &context, const std::string &command)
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

        if (command == "alarm.raise" || command == "alarm.clear" || command == "fault.raise" || command == "fault.clear")
        {
            const bool isFault = command.rfind("fault", 0) == 0;
            const bool active = command.find("raise") != std::string::npos;
            std::vector<PendingEvent> events;
            {
                std::lock_guard<std::mutex> lock(context.mutex);
                events = SetSafetyFlagLocked(context, isFault ? "fault" : "alarm", active);
            }
            DispatchEvents(deviceIndex, context.channelBinding, events);
            return 1;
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

IOUI_API DeviceInfo *IOUI_CALL Initialize()
{
    g_deviceInfo.InputCount = static_cast<BYTE>(kLegacyIoCount);
    g_deviceInfo.OutputCount = static_cast<BYTE>(kLegacyIoCount);
    g_deviceInfo.AxisCount = static_cast<BYTE>(kLegacyIoCount);
    return &g_deviceInfo;
}

IOUI_API int IOUI_CALL SetPluginRuntimeRoot(const char *runtimeRoot)
{
    if (!runtimeRoot || runtimeRoot[0] == '\0')
    {
        return 0;
    }
    dh::Paths::Instance().SetRuntimeRoot(runtimeRoot);
    SIMULATOR_LOGI("SetPluginRuntimeRoot root=%s config_dir=%s", runtimeRoot, dh::Paths::Instance().GetConfigDir().c_str());
    return 1;
}

IOUI_API int IOUI_CALL OpenDevice(uint8 deviceIndex)
{
    std::lock_guard<std::mutex> contextsLock(g_contextsMutex);
    if (g_contexts.find(deviceIndex) != g_contexts.end())
    {
        return 1;
    }

    auto insertResult = g_contexts.try_emplace(deviceIndex);
    DeviceContext &context = insertResult.first->second;
    context.config = LoadConfig(deviceIndex);
    ResetStateLocked(context);
    context.running.store(true);
    context.worker = std::thread(WorkerLoop, deviceIndex);
    SIMULATOR_LOGI("OpenDevice device=%u web_enabled=%d web_port=%d", static_cast<unsigned int>(deviceIndex), context.config.webEnabled ? 1 : 0, context.config.webPort);
    if (context.config.webEnabled)
    {
        StartWebServerIfNeeded(context.config.webPort);
    }
    return 1;
}

IOUI_API int IOUI_CALL CloseDevice(uint8 deviceIndex)
{
    std::unique_lock<std::mutex> contextsLock(g_contextsMutex);
    auto contextIt = g_contexts.find(deviceIndex);
    if (contextIt == g_contexts.end())
    {
        return 1;
    }

    DeviceContext &context = contextIt->second;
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

IOUI_API int IOUI_CALL SetDeviceDO(uint8 deviceIndex, short *InDOStatus)
{
    return WithContext(deviceIndex, [deviceIndex, InDOStatus](DeviceContext &context) -> int
                       {
        std::vector<PendingEvent> events;
        {
            std::lock_guard<std::mutex> lock(context.mutex);
            events = ApplyDoStatusLocked(context, InDOStatus, kLegacyIoCount);
            // V1 路径: 把整型值同步到高精度镜像, 保证 doStatusF 始终有效 (快照 do_f 与 do 一致)
            for (size_t index = 0; index < kDoCount; ++index)
            {
                context.doStatusF[index] = static_cast<float>(context.doStatus[index]);
            }
        }
        DispatchEvents(deviceIndex, context.channelBinding, events);
        return 1; });
}

// V2: float 版 DO 写入 (工程量直达, 不经 short)。宿主通过 PDLLGetSymbol 探测本入口,
// 老宿主不调用它, 新宿主优先用它; 老插件不导出它 → 宿主自动回落到 SetDeviceDO。
// 语义: InDOStatus[i] 就是该通道的工程量 (deg / mm / %), 不再有 1 单位量化。
IOUI_API int IOUI_CALL SetDeviceDOF(uint8 deviceIndex, float *InDOStatus)
{
    if (!InDOStatus)
    {
        return 0;
    }

    return WithContext(deviceIndex, [deviceIndex, InDOStatus](DeviceContext &context) -> int
                       {
        std::vector<PendingEvent> events;
        {
            std::lock_guard<std::mutex> lock(context.mutex);

            // V2 权威值: 高精度落地
            for (size_t index = 0; index < kDoCount; ++index)
            {
                context.doStatusF[index] = InDOStatus[index];
            }

            // 生成 V1 整型投影: 门/机构/特效/急停等既有业务逻辑与老消费方继续读 doStatus。
            // 用四舍五入而非截断 —— 截断会让 18.99 变 18 (误差近 1 个单位) 且系统性偏向零。
            std::array<short, kDoCount> projected{};
            for (size_t index = 0; index < kDoCount; ++index)
            {
                const float value = InDOStatus[index];
                projected[index] = static_cast<short>(value < 0.0f ? value - 0.5f : value + 0.5f);
            }

            events = ApplyDoStatusLocked(context, projected.data(), kLegacyIoCount);
        }
        DispatchEvents(deviceIndex, context.channelBinding, events);
        return 1; });
}

// V2: float 版 DO 读回 (与 SetDeviceDOF 配对, 让宿主读回路径也无损失)。
IOUI_API int IOUI_CALL GetDeviceDOF(uint8 deviceIndex, float *OutDOStatus)
{
    if (!OutDOStatus)
    {
        return 0;
    }

    return WithContext(deviceIndex, [OutDOStatus](DeviceContext &context) -> int
                       {
        std::lock_guard<std::mutex> lock(context.mutex);
        std::memcpy(OutDOStatus, context.doStatusF.data(), kLegacyIoCount * sizeof(float));
        return 1; });
}

// V2: int32 版 AD 读回。宿主早已声明/探测/调用该入口 (见 ExternalIO::GetDeviceAD(vector<int32_t>)
// 与 HasGetDeviceAD_INT), 但本插件此前既未实现也未在 Module.def 导出 → 宿主恒回落 V1 short。
// 补上后 AD 方向与 DO 方向的 V2 范式保持一致。
IOUI_API int IOUI_CALL GetDeviceAD_INT(uint8 deviceIndex, int32_t *OutADStatus)
{
    if (!OutADStatus)
    {
        return 0;
    }

    return WithContext(deviceIndex, [OutADStatus](DeviceContext &context) -> int
                       {
        std::lock_guard<std::mutex> lock(context.mutex);
        for (size_t index = 0; index < kLegacyIoCount; ++index)
        {
            OutADStatus[index] = static_cast<int32_t>(context.adStatus[index]);
        }
        return 1; });
}

IOUI_API int IOUI_CALL GetDeviceDO(uint8 deviceIndex, short *OutDOStatus)
{
    if (!OutDOStatus)
    {
        return 0;
    }

    return WithContext(deviceIndex, [OutDOStatus](DeviceContext &context) -> int
                       {
        std::lock_guard<std::mutex> lock(context.mutex);
        std::memcpy(OutDOStatus, context.doStatus.data(), kLegacyIoCount * sizeof(short));
        return 1; });
}

IOUI_API int IOUI_CALL GetDeviceDI(uint8 deviceIndex, BYTE *OutDIStatus)
{
    if (!OutDIStatus)
    {
        return 0;
    }

    return WithContext(deviceIndex, [OutDIStatus](DeviceContext &context) -> int
                       {
        std::lock_guard<std::mutex> lock(context.mutex);
        std::memcpy(OutDIStatus, context.diStatus.data(), kLegacyIoCount * sizeof(BYTE));
        return 1; });
}

IOUI_API int IOUI_CALL GetDeviceAD(uint8 deviceIndex, short *OutADStatus)
{
    if (!OutADStatus)
    {
        return 0;
    }

    return WithContext(deviceIndex, [OutADStatus](DeviceContext &context) -> int
                       {
        std::lock_guard<std::mutex> lock(context.mutex);
        std::memcpy(OutADStatus, context.adStatus.data(), kLegacyIoCount * sizeof(short));
        return 1; });
}

IOUI_API int IOUI_CALL RefreshStreamingData(uint8 deviceIndex, BYTE *Data, unsigned int Size)
{
    return 0;
}

IOUI_API int IOUI_CALL WritePluginChannel(uint8 deviceIndex, const char *channelName, const BYTE *data, unsigned int size)
{
    if (!channelName)
    {
        return 0;
    }

    return WithContext(deviceIndex, [deviceIndex, channelName, data, size](DeviceContext &context) -> int
                       {
        const std::string channel(channelName);
        if (channel == "dmx.managed.protocol.v1") return size == 0 ? 0x444D5831 : 0;
        if (channel == "dmx.managed.begin.v1" || channel == "dmx.managed.end.v1" || channel == "dmx.managed.resume.v1")
        {
            if (size != 0) return 0;
            std::lock_guard<std::mutex> lock(context.mutex);
            context.arrayManaged = channel != "dmx.managed.resume.v1";
            context.arrayEnabled = false; context.arrayReady = false;
            context.arrayDmxStaged.fill(0);
            return 1;
        }
        if (channel == "dmx.managed.enable.v1")
        {
            if (!data || size != 1 || data[0] > 1) return 0;
            std::lock_guard<std::mutex> lock(context.mutex);
            if (!context.arrayManaged || (data[0] && !context.arrayReady)) return 0;
            context.arrayEnabled = data[0] != 0;
            if (context.arrayEnabled) { context.arrayDmxOutput = context.arrayDmxStaged; ++context.arrayFrames; }
            return 1;
        }
        if (channel == "dmx.frame" || channel == "dmx.managed.step.v1" || channel == "dmx.managed.close.v1")
        {
            if (!data || (size != 512 && size != 513)) return 0;
            const bool close = channel == "dmx.managed.close.v1";
            const bool step = channel == "dmx.managed.step.v1";
            std::lock_guard<std::mutex> lock(context.mutex);
            if ((close || step) && (!context.arrayManaged || (step && !context.arrayEnabled))) return 0;
            context.arrayDmxStaged[0] = size == 513 ? data[0] : 0;
            std::memcpy(context.arrayDmxStaged.data() + 1, data + (size == 513 ? 1 : 0), 512);
            context.arrayReady = !close;
            if (close || step || context.arrayEnabled || !context.arrayManaged)
            {
                context.arrayDmxOutput = context.arrayDmxStaged; ++context.arrayFrames;
            }
            if (close) context.arrayEnabled = false;
            return 1;
        }
        if (channel == "array.snapshot")
        {
            std::string snapshot;
            { std::lock_guard<std::mutex> lock(context.mutex); snapshot = BuildSnapshotJson(context); }
            return context.channelBinding.DispatchText(deviceIndex, "array.snapshot", snapshot);
        }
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

        return 0; });
}

IOUI_API int IOUI_CALL SetPluginChannelDispatcher(uint8 deviceIndex, PluginChannelDispatcher dispatcher, void *userData)
{
    return WithContext(deviceIndex, [dispatcher, userData](DeviceContext &context) -> int
                       { return context.channelBinding.SetDispatcher(dispatcher, userData); });
}
