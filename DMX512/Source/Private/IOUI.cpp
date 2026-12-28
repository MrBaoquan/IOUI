/**
 * DMX512 IOUI plugin
 * Primary data plane: PluginChannel "dmx.frame"
 * Compatibility: DO/DOF for IOStudio output tests and simple single-color matrices
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdint.h>
#include <algorithm>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "IOUI.h"
#include "IOUIChannelHelper.hpp"
#include "Paths.hpp"
#include "DmxConfig.h"
#include "DmxEngine.h"

DeviceInfo devInfo;
static DmxConfig g_config;
static std::map<uint8, std::unique_ptr<DmxEngine>> g_engines;
static std::map<uint8, ioui::PluginChannelBinding> g_channelBindings;
static std::mutex g_mutex;

static bool FileExists(const std::string& path)
{
    const DWORD attributes = GetFileAttributesA(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

static std::string ConfigPath()
{
    const auto& paths = DevelopHelper::Paths::Instance();
    // 1) 宿主下发的插件配置根 (IOStudio -project / Unity): <root>/Config/DMX512/config.ini
    // 2) 插件同目录 (IOStudio 非项目模式 / 手工部署): ExternalLibraries/Config/DMX512/config.ini
    const std::string hostPath = paths.GetConfigDir() + "DMX512\\config.ini";
    if (FileExists(hostPath))
        return hostPath;

    const std::string modulePath = paths.GetModuleDir() + "Config\\DMX512\\config.ini";
    if (FileExists(modulePath))
        return modulePath;

    return hostPath;
}

static DmxConfig LoadConfigForDevice(uint8 deviceIndex)
{
    return DmxConfig::Load(ConfigPath(), deviceIndex);
}

static std::string BuildFallbackCapabilitiesJson()
{
    return std::string("{\"plugin\":\"DMX512\",\"version\":1,\"outputs\":")
        + std::to_string(g_config.outputCount)
        + ",\"transports\":[\"simulator\",\"raw_serial\",\"enttec_usb_pro\",\"artnet\"]"
        + ",\"config\":" + g_config.ToJson()
        + ",\"channels\":["
          "{\"name\":\"dmx.frame\",\"direction\":\"host_to_plugin\",\"contentType\":\"application/octet-stream\",\"mode\":\"stream\"},"
          "{\"name\":\"dmx.test\",\"direction\":\"host_to_plugin\",\"contentType\":\"application/json\",\"mode\":\"request\"},"
          "{\"name\":\"dmx.blackout\",\"direction\":\"host_to_plugin\",\"contentType\":\"application/octet-stream\",\"mode\":\"request\"},"
          "{\"name\":\"dmx.status\",\"direction\":\"plugin_to_host\",\"contentType\":\"application/json\",\"mode\":\"event\"},"
          "{\"name\":\"_capabilities\",\"direction\":\"bidirectional\",\"contentType\":\"application/json\",\"mode\":\"request\"}"
          "]}";
}

static void DispatchStatus(uint8 deviceIndex)
{
    auto bindingIt = g_channelBindings.find(deviceIndex);
    if (bindingIt == g_channelBindings.end() || !bindingIt->second.HasDispatcher())
        return;

    auto engineIt = g_engines.find(deviceIndex);
    if (engineIt == g_engines.end() || !engineIt->second)
        return;

    bindingIt->second.DispatchEventJson(deviceIndex, "dmx.status", engineIt->second->StatusJson());
}

static std::string ExtractJsonStringField(const std::string& json, const char* fieldName)
{
    if (!fieldName)
        return std::string();
    const std::string token = std::string("\"") + fieldName + "\"";
    const auto fieldPos = json.find(token);
    if (fieldPos == std::string::npos)
        return std::string();
    const auto colonPos = json.find(':', fieldPos + token.size());
    if (colonPos == std::string::npos)
        return std::string();
    const auto firstQuote = json.find('"', colonPos + 1);
    if (firstQuote == std::string::npos)
        return std::string();
    const auto secondQuote = json.find('"', firstQuote + 1);
    if (secondQuote == std::string::npos)
        return std::string();
    return json.substr(firstQuote + 1, secondQuote - firstQuote - 1);
}

IOUI_API DeviceInfo* __stdcall Initialize()
{
    g_config = LoadConfigForDevice(0);
    devInfo.InputCount = 0;
    devInfo.OutputCount = static_cast<BYTE>(g_config.outputCount);
    devInfo.AxisCount = 0;
    return &devInfo;
}

IOUI_API int __stdcall SetPluginRuntimeRoot(const char* runtimeRoot)
{
    if (runtimeRoot && runtimeRoot[0])
        DevelopHelper::Paths::Instance().SetRuntimeRoot(runtimeRoot);
    return 1;
}

IOUI_API int __stdcall OpenDevice(uint8 deviceIndex)
{
    std::unique_ptr<DmxEngine> engine = std::make_unique<DmxEngine>();
    DmxConfig config = LoadConfigForDevice(deviceIndex);
    std::string error;
    if (!engine->Open(config, error))
    {
        return 0;
    }

    {
        std::lock_guard<std::mutex> lock(g_mutex);
        auto existing = g_engines.find(deviceIndex);
        if (existing != g_engines.end())
            existing->second->Close();
        g_engines[deviceIndex] = std::move(engine);
        g_channelBindings[deviceIndex];
    }
    DispatchStatus(deviceIndex);
    return 1;
}

IOUI_API int __stdcall CloseDevice(uint8 deviceIndex)
{
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        auto it = g_engines.find(deviceIndex);
        if (it != g_engines.end())
        {
            it->second->Close();
            g_engines.erase(it);
        }
        g_channelBindings.erase(deviceIndex);
    }
    return 1;
}

IOUI_API int __stdcall SetDeviceDO(uint8 deviceIndex, short* InDOStatus)
{
    if (!InDOStatus)
        return 0;
    std::lock_guard<std::mutex> lock(g_mutex);
    auto it = g_engines.find(deviceIndex);
    if (it == g_engines.end() || !it->second)
        return 0;
    const int count = it->second->Config().outputCount;
    std::vector<float> values(count, 0.0f);
    for (int i = 0; i < count; ++i)
        values[i] = static_cast<float>(InDOStatus[i]);
    return it->second->SetDof(values.data(), count) ? 1 : 0;
}

IOUI_API int __stdcall SetDeviceDOF(uint8 deviceIndex, float* InDOStatus)
{
    if (!InDOStatus)
        return 0;
    std::lock_guard<std::mutex> lock(g_mutex);
    auto it = g_engines.find(deviceIndex);
    if (it == g_engines.end() || !it->second)
        return 0;
    return it->second->SetDof(InDOStatus, it->second->Config().outputCount) ? 1 : 0;
}

IOUI_API int __stdcall GetDeviceDO(uint8 deviceIndex, short* OutDOStatus)
{
    if (!OutDOStatus)
        return 0;
    std::lock_guard<std::mutex> lock(g_mutex);
    auto it = g_engines.find(deviceIndex);
    if (it == g_engines.end() || !it->second)
        return 0;
    return it->second->GetDofShort(OutDOStatus, it->second->Config().outputCount) ? 1 : 0;
}

IOUI_API int __stdcall GetDeviceDOF(uint8 deviceIndex, float* OutDOStatus)
{
    if (!OutDOStatus)
        return 0;
    std::lock_guard<std::mutex> lock(g_mutex);
    auto it = g_engines.find(deviceIndex);
    if (it == g_engines.end() || !it->second)
        return 0;
    return it->second->GetDof(OutDOStatus, it->second->Config().outputCount) ? 1 : 0;
}

IOUI_API int __stdcall GetDeviceDI(uint8 deviceIndex, BYTE* OutDIStatus)
{
    (void)deviceIndex;
    if (OutDIStatus)
        std::fill(OutDIStatus, OutDIStatus + devInfo.InputCount, 0);
    return 1;
}

IOUI_API int __stdcall GetDeviceAD(uint8 deviceIndex, short* OutADStatus)
{
    (void)deviceIndex;
    if (OutADStatus)
        std::fill(OutADStatus, OutADStatus + devInfo.AxisCount, 0);
    return 1;
}

IOUI_API int __stdcall GetDeviceAD_INT(uint8 deviceIndex, int32_t* OutADStatus)
{
    (void)deviceIndex;
    if (OutADStatus)
        std::fill(OutADStatus, OutADStatus + devInfo.AxisCount, 0);
    return 1;
}

IOUI_API int __stdcall RefreshStreamingData(uint8 deviceIndex, BYTE* Data, unsigned int Size)
{
    (void)deviceIndex;
    (void)Data;
    (void)Size;
    return 0;
}

IOUI_API int __stdcall WritePluginChannel(uint8 deviceIndex, const char* channelName, const BYTE* data, unsigned int size)
{
    if (!channelName)
        return 0;

    auto bindingIt = g_channelBindings.find(deviceIndex);
    if (bindingIt == g_channelBindings.end())
        return 0;

    const std::string channel(channelName);

    if (channel == ioui::ReservedChannels::Capabilities)
    {
        std::string json;
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            auto engineIt = g_engines.find(deviceIndex);
            json = (engineIt != g_engines.end() && engineIt->second)
                ? engineIt->second->CapabilitiesJson()
                : BuildFallbackCapabilitiesJson();
        }
        // 宿主回调可能重入插件接口，必须在释放 g_mutex 之后再派发。
        return bindingIt->second.DispatchText(deviceIndex, ioui::ReservedChannels::Capabilities, json);
    }

    if (channel == ioui::ReservedChannels::RpcRequest)
    {
        const std::string request = ioui::BytesToString(data, size);
        const std::string requestId = ExtractJsonStringField(request, "requestId");
        const std::string topic = ExtractJsonStringField(request, "topic");
        if (topic == "plugin.capabilities" || topic == "dmx.capabilities")
        {
            std::string json;
            {
                std::lock_guard<std::mutex> lock(g_mutex);
                auto engineIt = g_engines.find(deviceIndex);
                json = (engineIt != g_engines.end() && engineIt->second)
                    ? engineIt->second->CapabilitiesJson()
                    : BuildFallbackCapabilitiesJson();
            }
            return bindingIt->second.DispatchRpcResponseJson(deviceIndex, requestId, true, json);
        }
        if (topic == "dmx.status")
        {
            std::string json;
            {
                std::lock_guard<std::mutex> lock(g_mutex);
                auto engineIt = g_engines.find(deviceIndex);
                json = (engineIt != g_engines.end() && engineIt->second)
                    ? engineIt->second->StatusJson()
                    : "{\"online\":false}";
            }
            return bindingIt->second.DispatchRpcResponseJson(deviceIndex, requestId, true, json);
        }
        if (!requestId.empty())
            return bindingIt->second.DispatchRpcResponseJson(
                deviceIndex, requestId, false, std::string(), "unsupported_topic", "unsupported DMX rpc topic");
        return 0;
    }

    if (channel == "dmx.status")
    {
        // 纯上行事件，不应在持有 g_mutex 时调用宿主回调。
        DispatchStatus(deviceIndex);
        return 1;
    }

    std::lock_guard<std::mutex> lock(g_mutex);
    auto engineIt = g_engines.find(deviceIndex);
    if (engineIt == g_engines.end() || !engineIt->second)
        return 0;

    if (channel == "dmx.managed.protocol.v1") return size == 0 ? 0x444D5831 : 0;
    if (channel == "dmx.managed.begin.v1") return size == 0 && engineIt->second->BeginManaged() ? 1 : 0;
    if (channel == "dmx.managed.end.v1") return size == 0 && engineIt->second->EndManaged() ? 1 : 0;
    if (channel == "dmx.managed.resume.v1") return size == 0 && engineIt->second->ResumeLegacy() ? 1 : 0;
    if (channel == "dmx.managed.enable.v1") return size == 1 && data && data[0] <= 1 && engineIt->second->EnableManaged(data[0] != 0) ? 1 : 0;
    if (channel == "dmx.managed.step.v1") return engineIt->second->SendManagedAndDrain(data, size, false) ? 1 : 0;
    if (channel == "dmx.managed.close.v1") return engineIt->second->SendManagedAndDrain(data, size, true) ? 1 : 0;

    if (channel == "dmx.frame")
        return engineIt->second->SubmitFrame(data, size) ? 1 : 0;

    if (channel == "dmx.test")
        return engineIt->second->SubmitTest(ioui::BytesToString(data, size)) ? 1 : 0;

    if (channel == "dmx.blackout")
        return engineIt->second->Blackout() ? 1 : 0;

    return 0;
}

IOUI_API int __stdcall SetPluginChannelDispatcher(uint8 deviceIndex, PluginChannelDispatcher dispatcher, void* userData)
{
    auto it = g_channelBindings.find(deviceIndex);
    if (it == g_channelBindings.end())
        return 0;
    return it->second.SetDispatcher(dispatcher, userData);
}

/**
 * Test/diagnostics export, not part of the IOUI ABI.
 * Returns the most recent transmitted frame (513 bytes: start code + 512 slots).
 */
extern "C" IOUI_API int __stdcall Dmx512GetLastFrame(
    uint8 deviceIndex,
    BYTE* outFrame,
    int capacity,
    int* outSize)
{
    if (!outFrame || !outSize)
        return 0;
    std::lock_guard<std::mutex> lock(g_mutex);
    auto it = g_engines.find(deviceIndex);
    if (it == g_engines.end() || !it->second)
        return 0;
    return it->second->GetLastFrame(outFrame, capacity, *outSize) ? 1 : 0;
}
