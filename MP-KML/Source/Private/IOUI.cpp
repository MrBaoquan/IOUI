/**
 * MP-KML IOUI ABI。
 *
 * 通道约定 (motion-channel-v1):
 *   DO[1]/DO[3]/DO[6] -> A0 pitch/roll/z
 *   DO[9]             -> A1 回中 (上升沿)
 *   DI/AD             -> 全部由 B0 实测与链路健康推导
 *   PluginChannel     -> in / out / _capabilities / _event / _rpc.req / _rpc.res
 */
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include "KmlDevice.h"

#include <algorithm>
#include <map>
#include <memory>
#include <mutex>
#include <string>

#include "IOUI.h"
#include "IOUIChannelHelper.hpp"
#include "IOUILog.hpp"
#include "KmlConfig.h"
#include "KmlProtocol.h"
#include "Paths.hpp"

#include "json/single_include/nlohmann/json.hpp"

namespace
{
    constexpr uint8_t kDoCount = 16;
    constexpr uint8_t kDiCount = 48;
    constexpr uint8_t kAdCount = 51;

    DeviceInfo g_deviceInfo;

    std::mutex g_devicesMutex;
    std::map<uint8_t, std::shared_ptr<kml::KmlDevice>> g_devices;

    std::mutex g_bindingsMutex;
    std::map<uint8_t, std::shared_ptr<ioui::PluginChannelBinding>> g_bindings;

    std::shared_ptr<ioui::PluginChannelBinding> GetOrCreateBinding(uint8_t deviceIndex)
    {
        std::lock_guard<std::mutex> lock(g_bindingsMutex);
        std::shared_ptr<ioui::PluginChannelBinding>& binding = g_bindings[deviceIndex];
        if (!binding)
        {
            binding = std::make_shared<ioui::PluginChannelBinding>();
        }
        return binding;
    }

    std::shared_ptr<kml::KmlDevice> FindDevice(uint8_t deviceIndex)
    {
        std::lock_guard<std::mutex> lock(g_devicesMutex);
        const auto it = g_devices.find(deviceIndex);
        return it == g_devices.end() ? std::shared_ptr<kml::KmlDevice>() : it->second;
    }

    std::string BuildCapabilitiesJson(const kml::KmlConfig& config)
    {
        nlohmann::json caps;
        caps["plugin_name"] = "MP-KML";
        caps["display_name"] = "动感平台-泰州科美伦";
        caps["protocol_version"] = "motion-channel-v1";
        caps["vendor_protocol"] = "kml-3dof-ascii-v1";
        caps["profile"] = "motion_seat_3dof";

        caps["transport"] = {
            { "command", {
                { "mode", "tcp_client" },
                { "remote", config.remoteIp },
                { "port", config.commandPort },
                { "rate_hz", 1000.0 / static_cast<double>(std::max(20, config.sendIntervalMs)) }
            } },
            { "status", {
                { "mode", config.statusMode == "client" ? "tcp_client" : "tcp_server" },
                { "port", config.statusPort },
                { "listen_ip", config.listenIp }
            } }
        };

        caps["supports_core_motion"] = true;
        caps["supports_motion_axes"] = nlohmann::json::array({ "pitch", "roll", "z" });
        caps["supports_common_controls"] = nlohmann::json::array({ "reset" });
        caps["supports_effect_channels"] = nlohmann::json::array();
        caps["supports_mech_channels"] = nlohmann::json::array();
        caps["supports_hw_aux_channels"] = nlohmann::json::array();
        caps["supports_di_channels"] = nlohmann::json::array({
            "system_ready", "alarm_active", "fault_active", "homed", "busy",
            "platform_at_target", "platform_in_motion", "interlock_ok"
        });
        caps["supports_ad_channels"] = nlohmann::json::array({
            "actual_z", "hw_ad_aux_1", "hw_ad_aux_2", "hw_ad_aux_3"
        });
        caps["supports_event_feedback"] = true;
        caps["private_channel_start"] = 64;

        caps["limits"] = {
            { "pitch_deg", config.limPitchDeg },
            { "roll_deg", config.limRollDeg },
            { "z_mm", config.limZMm }
        };
        caps["reset"] = {
            { "on_open", config.resetOnOpen },
            { "home_mm", nlohmann::json::array({ config.resetHomeMm[0], config.resetHomeMm[1], config.resetHomeMm[2] }) },
            { "timeout_ms", config.resetTimeoutMs }
        };
        caps["direction"] = {
            { "invert_pitch", config.invertPitch },
            { "invert_roll", config.invertRoll },
            { "invert_z", config.invertZ }
        };

        // 通用动感平台测试台的能力清单（motion.ui）。
        // channel 表达标准语义，key 表达 IOStudio/IOUI 命名；只有这里声明的轴/反馈才会渲染。
        nlohmann::json kmlAxes = nlohmann::json::array();
        kmlAxes.push_back({
            { "channel", 1 }, { "key", "OAxis_01" }, { "label", "俯仰" }, { "unit", "°" },
            { "min", -config.limPitchDeg }, { "max", config.limPitchDeg },
            { "step", 0.5 }, { "neutral", 0.0 },
            { "presets", nlohmann::json::array({ 2.0, -2.0 }) }
        });
        kmlAxes.push_back({
            { "channel", 3 }, { "key", "OAxis_03" }, { "label", "横滚" }, { "unit", "°" },
            { "min", -config.limRollDeg }, { "max", config.limRollDeg },
            { "step", 0.5 }, { "neutral", 0.0 },
            { "presets", nlohmann::json::array({ 1.5, -1.5 }) }
        });
        kmlAxes.push_back({
            { "channel", 6 }, { "key", "OAxis_06" }, { "label", "升沉" }, { "unit", "mm" },
            { "min", -config.limZMm }, { "max", config.limZMm },
            { "step", 5.0 }, { "neutral", 0.0 },
            { "presets", nlohmann::json::array({ 30.0, -30.0 }) }
        });

        caps["motion"] = {
            { "channel_range", nlohmann::json::array({
                { { "channel", "OAxis_01" }, { "min", -config.limPitchDeg }, { "max", config.limPitchDeg }, { "unit", "deg" } },
                { { "channel", "OAxis_03" }, { "min", -config.limRollDeg }, { "max", config.limRollDeg }, { "unit", "deg" } },
                { { "channel", "OAxis_06" }, { "min", -config.limZMm }, { "max", config.limZMm }, { "unit", "mm" } }
            }) },
            { "ui", {
                { "axes", kmlAxes },
                { "reset", { { "channel", 9 }, { "key", "OAxis_09" }, { "label", "回中复位" } } },
                { "feedback", {
                    { "di", nlohmann::json::array({
                        { { "key", "Button_00" }, { "label", "SystemReady" }, { "role", "ready" } },
                        { { "key", "Button_05" }, { "label", "LinkFault" }, { "role", "fault" } },
                        { { "key", "Button_06" }, { "label", "Homed" }, { "role", "homed" } },
                        { { "key", "Button_46" }, { "label", "FeedbackAlive" }, { "role", "link" } }
                    }) },
                    { "ad", nlohmann::json::array({
                        { { "key", "Axis_05" }, { "label", "ActualZ" }, { "unit", "mm" }, { "scale", 1.0 } },
                        { { "key", "Axis_48" }, { "label", "1 号缸" }, { "unit", "mm" }, { "scale", 0.1 } },
                        { { "key", "Axis_49" }, { "label", "2 号缸" }, { "unit", "mm" }, { "scale", 0.1 } },
                        { { "key", "Axis_50" }, { "label", "3 号缸" }, { "unit", "mm" }, { "scale", 0.1 } }
                    }) }
                } },
                { "notes", "厂商协议无软件急停；未声明轴不会在测试台渲染。" }
            } }
        };
        caps["feedback"] = {
            { "measured", nlohmann::json::array({ "cylinder_1", "cylinder_2", "cylinder_3" }) },
            { "derived", nlohmann::json::array({ "actual_z" }) },
            { "device_ack", false },
            { "hardware_fault_code", false }
        };

        caps["channels"] = nlohmann::json::array();
        caps["channels"].push_back({ { "name", "in" }, { "direction", "plugin_to_host" }, { "contentType", "text/plain" }, { "mode", "stream" } });
        caps["channels"].push_back({ { "name", "out" }, { "direction", "host_to_plugin" }, { "contentType", "text/plain" }, { "mode", "command" } });
        caps["channels"].push_back({ { "name", "_capabilities" }, { "direction", "bidirectional" }, { "contentType", "application/json" }, { "mode", "request" } });
        caps["channels"].push_back({ { "name", "_event" }, { "direction", "plugin_to_host" }, { "contentType", "application/json" }, { "mode", "event" } });
        caps["channels"].push_back({ { "name", "_rpc.req" }, { "direction", "host_to_plugin" }, { "contentType", "application/json" }, { "mode", "request" } });
        caps["channels"].push_back({ { "name", "_rpc.res" }, { "direction", "plugin_to_host" }, { "contentType", "application/json" }, { "mode", "response" } });

        caps["notes"] =
            "P/R 固定 2 位小数, Z 1 位小数; Z 默认限幅 ±50mm "
            "(厂商规格 ±100 与 100mm 缸行程/中位 50 冲突, 现场确认后可调 lim_z). "
            "厂商协议无 yaw / duration / speed / 急停 / 使能 / 设备 ACK, 这些标准通道安全忽略; "
            "DI fault_active 仅表示通信与解析故障, 不是平台硬件故障码; "
            "platform_at_target 在未启用几何参数时仅按 Z 轴判定; "
            "actual_pitch/actual_roll 需要现场三缸几何参数 (P2) 后才会上报.";

        return caps.dump(2, ' ', false);
    }

    bool TryReadHeights(const nlohmann::json& payload, double out[3], std::string& error)
    {
        nlohmann::json value = payload;
        if (value.is_string())
        {
            try
            {
                value = nlohmann::json::parse(value.get<std::string>());
            }
            catch (...)
            {
                error = "invalid_payload";
                return false;
            }
        }

        if (!value.is_object())
        {
            error = "payload_must_be_object";
            return false;
        }

        const nlohmann::json* heights = nullptr;
        const auto hIt = value.find("h");
        if (hIt != value.end())
        {
            heights = &(*hIt);
        }
        else
        {
            const auto heightsIt = value.find("heights");
            if (heightsIt != value.end())
            {
                heights = &(*heightsIt);
            }
        }

        if (!heights || !heights->is_array() || heights->size() != 3)
        {
            error = "h_must_be_array_of_3";
            return false;
        }

        for (int index = 0; index < 3; ++index)
        {
            const nlohmann::json& item = (*heights)[static_cast<size_t>(index)];
            if (!item.is_number())
            {
                error = "h_must_be_numeric";
                return false;
            }
            out[index] = item.get<double>();
        }
        return true;
    }

    int HandleRpcRequest(
        uint8_t deviceIndex,
        const std::string& request,
        const std::shared_ptr<ioui::PluginChannelBinding>& binding)
    {
        nlohmann::json envelope;
        try
        {
            envelope = nlohmann::json::parse(request);
        }
        catch (...)
        {
            return 0;
        }

        const std::string requestId = envelope.value("requestId", std::string());
        const std::string topic = envelope.value("topic", std::string());
        const nlohmann::json payload = envelope.value("payload", nlohmann::json::object());

        if (topic == "plugin.capabilities" || topic == "kml.capabilities")
        {
            const auto device = FindDevice(deviceIndex);
            kml::KmlConfig config;
            if (device)
            {
                config = device->Config();
            }
            else
            {
                kml::LoadKmlConfig(deviceIndex, &config);
            }
            return binding->DispatchRpcResponseJson(deviceIndex, requestId, true, BuildCapabilitiesJson(config));
        }

        const auto device = FindDevice(deviceIndex);

        if (topic == "kml.state")
        {
            if (!device)
            {
                return binding->DispatchRpcResponseJson(
                    deviceIndex, requestId, false, std::string(), "device_not_open", "MP-KML device is not open");
            }
            return binding->DispatchRpcResponseJson(deviceIndex, requestId, true, device->BuildStateJson());
        }

        if (topic == "kml.reset")
        {
            if (!device)
            {
                return binding->DispatchRpcResponseJson(
                    deviceIndex, requestId, false, std::string(), "device_not_open", "MP-KML device is not open");
            }
            device->RequestReset("rpc");
            return binding->DispatchRpcResponseJson(
                deviceIndex, requestId, true, "{\"accepted\":true,\"state\":\"homing\"}");
        }

        if (topic == "kml.position.set")
        {
            if (!device)
            {
                return binding->DispatchRpcResponseJson(
                    deviceIndex, requestId, false, std::string(), "device_not_open", "MP-KML device is not open");
            }

            double heights[3] = { 0.0, 0.0, 0.0 };
            std::string parseError;
            if (!TryReadHeights(payload, heights, parseError))
            {
                return binding->DispatchRpcResponseJson(
                    deviceIndex, requestId, false, std::string(), "invalid_payload", parseError);
            }

            for (int index = 0; index < 3; ++index)
            {
                heights[index] = std::max(0.0, std::min(100.0, heights[index]));
            }

            std::string sendError;
            if (!device->SendPositionOnce(heights, &sendError))
            {
                return binding->DispatchRpcResponseJson(
                    deviceIndex, requestId, false, std::string(), sendError, "MP-KML direct position was rejected");
            }

            nlohmann::json response = {
                { "accepted", true },
                { "h", nlohmann::json::array({ heights[0], heights[1], heights[2] }) }
            };
            return binding->DispatchRpcResponseJson(deviceIndex, requestId, true, response.dump());
        }

        if (requestId.empty())
        {
            return 0;
        }
        return binding->DispatchRpcResponseJson(
            deviceIndex, requestId, false, std::string(), "unsupported_topic", "unsupported MP-KML RPC topic");
    }
}

IOUI_API DeviceInfo* IOUI_CALL Initialize()
{
    IOUI::Log::Init("MP-KML");
    g_deviceInfo.InputCount = kDiCount;
    g_deviceInfo.OutputCount = kDoCount;
    g_deviceInfo.AxisCount = kAdCount;
    IOUI_LOGI("MP-KML Initialize: DI=%u DO=%u AD=%u (motion-channel-v1)",
        static_cast<unsigned>(kDiCount),
        static_cast<unsigned>(kDoCount),
        static_cast<unsigned>(kAdCount));
    return &g_deviceInfo;
}

IOUI_API int IOUI_CALL SetPluginRuntimeRoot(const char* runtimeRoot)
{
    if (!runtimeRoot || runtimeRoot[0] == '\0')
    {
        return 0;
    }
    DevelopHelper::Paths::Instance().SetRuntimeRoot(runtimeRoot);
    IOUI_LOGI("MP-KML runtime root: %s (config dir: %s)",
        runtimeRoot,
        DevelopHelper::Paths::Instance().GetConfigDir().c_str());
    return 1;
}

IOUI_API int IOUI_CALL OpenDevice(uint8 deviceIndex)
{
    {
        std::lock_guard<std::mutex> lock(g_devicesMutex);
        if (g_devices.find(deviceIndex) != g_devices.end())
        {
            return 1;
        }
    }

    kml::KmlConfig config;
    kml::LoadKmlConfig(deviceIndex, &config);

    const auto binding = GetOrCreateBinding(deviceIndex);
    auto device = std::make_shared<kml::KmlDevice>(deviceIndex, config);
    device->SetEventSink([deviceIndex, binding](const std::string& eventName, const std::string& payload) {
        binding->DispatchEventJson(deviceIndex, eventName, payload);
    });
    device->SetRawInSink([deviceIndex, binding](const std::string& line) {
        binding->DispatchText(deviceIndex, "in", line);
    });

    if (!device->Start())
    {
        IOUI_LOGE("MP-KML[%u] OpenDevice failed", static_cast<unsigned>(deviceIndex));
        return 0;
    }

    {
        std::lock_guard<std::mutex> lock(g_devicesMutex);
        const auto it = g_devices.find(deviceIndex);
        if (it != g_devices.end())
        {
            // 并发 Open 的极端情况: 已有实例, 丢弃本次启动结果。
            device->Stop();
            return 1;
        }
        g_devices[deviceIndex] = device;
    }
    return 1;
}

IOUI_API int IOUI_CALL CloseDevice(uint8 deviceIndex)
{
    std::shared_ptr<kml::KmlDevice> device;
    {
        std::lock_guard<std::mutex> lock(g_devicesMutex);
        const auto it = g_devices.find(deviceIndex);
        if (it == g_devices.end())
        {
            return 1;
        }
        device = it->second;
        g_devices.erase(it);
    }

    if (device)
    {
        device->Stop();
    }
    return 1;
}

IOUI_API int IOUI_CALL SetDeviceDO(uint8 deviceIndex, short* InDOStatus)
{
    if (!InDOStatus)
    {
        return 0;
    }
    const auto device = FindDevice(deviceIndex);
    if (!device)
    {
        return 0;
    }
    device->ApplyDO(InDOStatus, kDoCount);
    return 1;
}

IOUI_API int IOUI_CALL SetDeviceDOF(uint8 deviceIndex, float* InDOStatus)
{
    if (!InDOStatus)
    {
        return 0;
    }
    const auto device = FindDevice(deviceIndex);
    if (!device)
    {
        return 0;
    }
    device->ApplyDOF(InDOStatus, kDoCount);
    return 1;
}

IOUI_API int IOUI_CALL GetDeviceDO(uint8 deviceIndex, short* OutDOStatus)
{
    if (!OutDOStatus)
    {
        return 0;
    }
    std::fill(OutDOStatus, OutDOStatus + kDoCount, static_cast<short>(0));
    const auto device = FindDevice(deviceIndex);
    if (!device)
    {
        return 0;
    }
    device->GetDOShort(OutDOStatus);
    return 1;
}

IOUI_API int IOUI_CALL GetDeviceDOF(uint8 deviceIndex, float* OutDOStatus)
{
    if (!OutDOStatus)
    {
        return 0;
    }
    std::fill(OutDOStatus, OutDOStatus + kDoCount, 0.0f);
    const auto device = FindDevice(deviceIndex);
    if (!device)
    {
        return 0;
    }
    device->GetDOFloat(OutDOStatus);
    return 1;
}

IOUI_API int IOUI_CALL GetDeviceDI(uint8 deviceIndex, BYTE* OutDIStatus)
{
    if (!OutDIStatus)
    {
        return 0;
    }
    std::fill(OutDIStatus, OutDIStatus + kDiCount, static_cast<BYTE>(0));
    const auto device = FindDevice(deviceIndex);
    if (!device)
    {
        return 0;
    }
    device->GetDI(OutDIStatus);
    return 1;
}

IOUI_API int IOUI_CALL GetDeviceAD(uint8 deviceIndex, short* OutADStatus)
{
    if (!OutADStatus)
    {
        return 0;
    }
    std::fill(OutADStatus, OutADStatus + kAdCount, static_cast<short>(0));
    const auto device = FindDevice(deviceIndex);
    if (!device)
    {
        return 0;
    }
    device->GetAD(OutADStatus);
    return 1;
}

IOUI_API int IOUI_CALL RefreshStreamingData(uint8 deviceIndex, BYTE* Data, unsigned int Size)
{
    (void)deviceIndex;
    (void)Data;
    (void)Size;
    return 0;
}

IOUI_API int IOUI_CALL WritePluginChannel(uint8 deviceIndex, const char* channelName, const BYTE* data, unsigned int size)
{
    if (!channelName)
    {
        return 0;
    }

    const std::string channel(channelName);

    if (channel == ioui::ReservedChannels::Capabilities)
    {
        const auto device = FindDevice(deviceIndex);
        kml::KmlConfig config;
        if (device)
        {
            config = device->Config();
        }
        else
        {
            kml::LoadKmlConfig(deviceIndex, &config);
        }
        const auto binding = GetOrCreateBinding(deviceIndex);
        return binding->DispatchText(deviceIndex, channel.c_str(), BuildCapabilitiesJson(config));
    }

    if (channel == ioui::ReservedChannels::RpcRequest)
    {
        const std::string request = ioui::BytesToString(data, size);
        if (request.empty())
        {
            return 0;
        }
        const auto binding = GetOrCreateBinding(deviceIndex);
        return HandleRpcRequest(deviceIndex, request, binding);
    }

    if (channel == "out")
    {
        const auto device = FindDevice(deviceIndex);
        if (!device)
        {
            return 0;
        }
        std::string payload = ioui::BytesToString(data, size);
        if (payload.empty())
        {
            return 0;
        }
        std::string error;
        return device->SendRawFrame(payload, &error) ? 1 : 0;
    }

    return 0;
}

IOUI_API int IOUI_CALL SetPluginChannelDispatcher(uint8 deviceIndex, PluginChannelDispatcher dispatcher, void* userData)
{
    const auto binding = GetOrCreateBinding(deviceIndex);
    return binding->SetDispatcher(dispatcher, userData);
}
