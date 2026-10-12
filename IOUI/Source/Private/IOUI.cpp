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
#include "IOUI.h"
#include "IOUIChannelHelper.hpp"

DeviceInfo devInfo;
std::map<uint8, ioui::PluginChannelBinding> g_channelBindings;

static std::string BuildCapabilitiesJson()
{
    return R"({
  "plugin": "IOUI",
  "version": 1,
  "rpc": true,
  "event": true,
    "message": true,
  "channels": [
    { "name": "_capabilities", "direction": "bidirectional", "contentType": "application/json", "mode": "request" },
    { "name": "_event", "direction": "plugin_to_host", "contentType": "application/json", "mode": "event" },
    { "name": "_rpc.req", "direction": "host_to_plugin", "contentType": "application/json", "mode": "request" },
        { "name": "_rpc.res", "direction": "plugin_to_host", "contentType": "application/json", "mode": "response" },
        { "name": "template.message.echo", "direction": "bidirectional", "contentType": "application/json", "mode": "message" }
  ]
})";
}

static std::string ExtractJsonStringField(const std::string& json, const char* fieldName)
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

IOUI_API DeviceInfo* __stdcall Initialize()
{
	devInfo.InputCount = 0;
	devInfo.OutputCount = 8;
	devInfo.AxisCount = 0;
    return &devInfo;
}

IOUI_API int __stdcall OpenDevice(uint8 deviceIndex)
{
    g_channelBindings[deviceIndex];
    return 1;
}

IOUI_API int __stdcall CloseDevice(uint8 deviceIndex)
{
    g_channelBindings.erase(deviceIndex);
    return 1;
}

IOUI_API int __stdcall SetDeviceDO(uint8 deviceIndex, short* InDOStatus)
{
    return 1;
}

IOUI_API int __stdcall GetDeviceDO(uint8 deviceIndex, short* OutDOStatus)
{
    return 1;
}

IOUI_API int __stdcall GetDeviceDI(uint8 deviceIndex, BYTE* OutDIStatus)
{
    return 1;
}

IOUI_API int __stdcall GetDeviceAD(uint8 deviceIndex, short* OutADStatus)
{
    return 1;
}

IOUI_API int __stdcall RefreshStreamingData(uint8 deviceIndex, BYTE* Data, unsigned int Size) 
{
	return 0;
}

IOUI_API int __stdcall WritePluginChannel(uint8 deviceIndex, const char* channelName, const BYTE* data, unsigned int size)
{
    auto it = g_channelBindings.find(deviceIndex);
    if (it == g_channelBindings.end() || !channelName)
    {
        return 0;
    }

    if (std::string(channelName) == ioui::ReservedChannels::Capabilities)
    {
        return it->second.DispatchText(deviceIndex, ioui::ReservedChannels::Capabilities, BuildCapabilitiesJson());
    }

    if (std::string(channelName) == ioui::ReservedChannels::RpcRequest)
    {
        const std::string request = ioui::BytesToString(data, size);
        const std::string requestId = ExtractJsonStringField(request, "requestId");
        const std::string topic = ExtractJsonStringField(request, "topic");

        if (topic == "plugin.capabilities" || topic == "template.capabilities")
        {
            return it->second.DispatchRpcResponseJson(deviceIndex, requestId, true, BuildCapabilitiesJson());
        }

        if (!requestId.empty())
        {
            return it->second.DispatchRpcResponseJson(deviceIndex, requestId, false, std::string(), "unsupported_topic", "unsupported template rpc topic");
        }
    }

    if (std::string(channelName) == "template.message.echo")
    {
        const std::string request = ioui::BytesToString(data, size);
        return it->second.DispatchText(deviceIndex, "template.message.echo", request);
    }

    return 0;
}

IOUI_API int __stdcall SetPluginChannelDispatcher(uint8 deviceIndex, void* dispatcher, void* userData)
{
    auto it = g_channelBindings.find(deviceIndex);
    if (it == g_channelBindings.end())
    {
        return 0;
    }

    // C ABI 以 void* 传递函数指针；MSVC 允许隐式转换，Clang/GCC 需要显式转换（Android 构建）。
    return it->second.SetDispatcher(reinterpret_cast<ioui::PluginChannelBinding::Dispatcher>(dispatcher), userData);
}
