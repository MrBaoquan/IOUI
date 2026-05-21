# MediaPipe 插件最小 C++ 骨架

版本: v1.0.0  
日期: 2026-04-27  
适用范围: 需要基于 `IOUI-SDK` 快速起一个 `MediaPipe Pose / Hands / Face / Body` 插件原型的场景

前置文档:

- `MediaPipe插件接入样例.md`
- `IOUI通用设备接入约定.md`
- `../IOUI-SDK/README.md`

---

## 1. 使用方式

建议流程:

1. 在 `IOUI-SDK` 目录运行 `./new_plugin.ps1 MediaPipeBody`。
2. 打开新生成项目里的 `Source/Private/IOUI.cpp`。
3. 先保留模板里基于 `IOUIChannelHelper.hpp` 的最小 channel 绑定层，再把下面这份骨架替换进去。
4. 先跑通 `_capabilities`、`_event`、`_rpc.req/_rpc.res`。
5. 再把真实 MediaPipe 采集和推理结果接到 `PublishChannel(...)`。

这份骨架的目标不是“直接可商用”，而是先把插件接入面和线程边界固定下来。

---

## 2. 最小 `IOUI.cpp` 骨架

```cpp
#define WIN32_LEAN_AND_MEAN
#include "IOUI.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace
{
    constexpr const char* kChannelCapabilities = "_capabilities";
    constexpr const char* kChannelEvent = "_event";
    constexpr const char* kChannelRpcReq = "_rpc.req";
    constexpr const char* kChannelRpcRes = "_rpc.res";
    constexpr const char* kChannelPoseLandmarks = "sensor.pose.landmarks";
    constexpr const char* kChannelHandsLandmarks = "sensor.hands.landmarks";
    constexpr const char* kChannelFaceBlendshapes = "sensor.face.blendshapes";

    constexpr size_t kDiCount = 8;
    constexpr size_t kAdCount = 8;

    struct DeviceContext
    {
        using PluginChannelDispatcher = void(__stdcall*)(uint8, const char*, const BYTE*, unsigned int, void*);

        std::mutex mutex;
        PluginChannelDispatcher dispatcher = nullptr;
        void* dispatcherUserData = nullptr;

        std::atomic<bool> running{ false };
        std::thread worker;

        BYTE di[kDiCount]{};
        short ad[kAdCount]{};

        uint64_t frameId = 0;
        bool sourceReady = false;
        bool trackingActive = false;
        bool primaryTargetPresent = false;

        std::string sourceName = "camera0";
    };

    DeviceInfo g_deviceInfo;
    std::mutex g_contextsMutex;
    std::unordered_map<uint8, std::shared_ptr<DeviceContext>> g_contexts;

    long long NowMs()
    {
        const auto now = std::chrono::time_point_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now());
        return static_cast<long long>(now.time_since_epoch().count());
    }

    std::string BuildCapabilitiesJson()
    {
        return R"({
  "plugin": "MediaPipeBody",
  "version": 1,
  "rpc": true,
  "event": true,
  "schemaVersion": "2026-04-27",
  "summary": {
    "di": ["online", "source_ready", "tracking_active", "primary_target_present"],
    "ad": ["fps_x100", "tracked_person_count", "primary_pose_confidence_x1000", "primary_face_confidence_x1000"]
  },
  "channels": [
    { "name": "sensor.pose.landmarks", "direction": "plugin_to_host", "contentType": "application/json", "mode": "stream", "rateHintHz": 30, "latestOnly": true, "schema": "mediapipe.pose.landmarks/v1" },
    { "name": "sensor.hands.landmarks", "direction": "plugin_to_host", "contentType": "application/json", "mode": "stream", "rateHintHz": 30, "latestOnly": true, "schema": "mediapipe.hands.landmarks/v1" },
    { "name": "sensor.face.blendshapes", "direction": "plugin_to_host", "contentType": "application/json", "mode": "stream", "rateHintHz": 30, "latestOnly": true, "schema": "mediapipe.face.blendshapes/v1" },
    { "name": "_event", "direction": "plugin_to_host", "contentType": "application/json", "mode": "event" },
    { "name": "_rpc.req", "direction": "host_to_plugin", "contentType": "application/json", "mode": "request" },
    { "name": "_rpc.res", "direction": "plugin_to_host", "contentType": "application/json", "mode": "response" }
  ],
  "topics": [
    "mediapipe.start",
    "mediapipe.stop",
    "mediapipe.set_options",
    "mediapipe.snapshot",
    "mediapipe.list_streams",
    "mediapipe.get_stats",
    "mediapipe.reset"
  ]
})";
    }

    bool PublishChannel(uint8 deviceIndex, const std::shared_ptr<DeviceContext>& context, const char* channelName, const std::string& payload)
    {
        std::lock_guard<std::mutex> lock(context->mutex);
        if (!context->dispatcher || !channelName)
        {
            return false;
        }

        context->dispatcher(
            deviceIndex,
            channelName,
            reinterpret_cast<const BYTE*>(payload.data()),
            static_cast<unsigned int>(payload.size()),
            context->dispatcherUserData);
        return true;
    }

    void PublishEvent(uint8 deviceIndex, const std::shared_ptr<DeviceContext>& context, const char* eventName, const std::string& payloadJson)
    {
        std::ostringstream stream;
        stream << "{\"name\":\"" << eventName << "\",\"timestampMs\":" << NowMs() << ",\"payload\":" << payloadJson << "}";
        PublishChannel(deviceIndex, context, kChannelEvent, stream.str());
    }

    std::string BuildPoseFrameJson(DeviceContext& context)
    {
        std::ostringstream stream;
        stream
            << "{"
            << "\"frameId\":" << context.frameId << ","
            << "\"timestampMs\":" << NowMs() << ","
            << "\"source\":\"" << context.sourceName << "\","
            << "\"personId\":\"p0\","
            << "\"trackingState\":\"tracked\","
            << "\"score\":0.982,"
            << "\"landmarks\":["
            << "{\"name\":\"nose\",\"x\":0.512,\"y\":0.182,\"z\":-0.122,\"visibility\":0.998},"
            << "{\"name\":\"left_shoulder\",\"x\":0.441,\"y\":0.318,\"z\":-0.085,\"visibility\":0.994},"
            << "{\"name\":\"right_shoulder\",\"x\":0.583,\"y\":0.319,\"z\":-0.091,\"visibility\":0.995}"
            << "]}"
            ;
        return stream.str();
    }

    void UpdateSummary(DeviceContext& context)
    {
        context.di[0] = 1;
        context.di[1] = context.sourceReady ? 1 : 0;
        context.di[2] = context.trackingActive ? 1 : 0;
        context.di[3] = context.primaryTargetPresent ? 1 : 0;

        context.ad[0] = 3000;
        context.ad[1] = context.primaryTargetPresent ? 1 : 0;
        context.ad[2] = context.trackingActive ? 982 : 0;
        context.ad[3] = 0;
    }

    void WorkerLoop(uint8 deviceIndex, const std::shared_ptr<DeviceContext>& context)
    {
        context->sourceReady = true;
        PublishEvent(deviceIndex, context, "source.ready", "{\"source\":\"camera0\"}");

        while (context->running.load())
        {
            {
                std::lock_guard<std::mutex> lock(context->mutex);
                ++context->frameId;
                context->trackingActive = true;
                context->primaryTargetPresent = true;
                UpdateSummary(*context);
            }

            PublishChannel(deviceIndex, context, kChannelPoseLandmarks, BuildPoseFrameJson(*context));
            std::this_thread::sleep_for(std::chrono::milliseconds(33));
        }
    }

    std::shared_ptr<DeviceContext> FindContext(uint8 deviceIndex)
    {
        std::lock_guard<std::mutex> lock(g_contextsMutex);
        auto it = g_contexts.find(deviceIndex);
        if (it == g_contexts.end())
        {
            return nullptr;
        }
        return it->second;
    }

    std::string BuildRpcResponse(const std::string& requestId, bool ok, const std::string& payloadJson, const char* errorCode = nullptr, const char* errorMessage = nullptr)
    {
        std::ostringstream stream;
        stream << "{\"requestId\":\"" << requestId << "\",\"ok\":" << (ok ? "true" : "false") << ",\"contentType\":\"application/json\",\"payload\":";
        if (ok)
        {
            stream << payloadJson;
        }
        else
        {
            stream << "null";
        }

        if (!ok && errorCode)
        {
            stream << ",\"errorCode\":\"" << errorCode << "\"";
        }
        if (!ok && errorMessage)
        {
            stream << ",\"errorMessage\":\"" << errorMessage << "\"";
        }
        stream << "}";
        return stream.str();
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

    int HandleRpcRequest(uint8 deviceIndex, const std::shared_ptr<DeviceContext>& context, const std::string& requestJson)
    {
        const std::string requestId = ExtractJsonStringField(requestJson, "requestId");
        const std::string topic = ExtractJsonStringField(requestJson, "topic");

        if (topic == "mediapipe.start")
        {
            PublishChannel(deviceIndex, context, kChannelRpcRes, BuildRpcResponse(requestId, true, "{\"started\":true}"));
            return 1;
        }

        if (topic == "mediapipe.stop")
        {
            PublishChannel(deviceIndex, context, kChannelRpcRes, BuildRpcResponse(requestId, true, "{\"stopped\":true}"));
            return 1;
        }

        if (topic == "mediapipe.snapshot")
        {
            PublishChannel(deviceIndex, context, kChannelRpcRes, BuildRpcResponse(requestId, true, BuildPoseFrameJson(*context)));
            return 1;
        }

        if (topic == "mediapipe.list_streams")
        {
            PublishChannel(deviceIndex, context, kChannelRpcRes, BuildRpcResponse(requestId, true, "{\"streams\":[\"pose\",\"hands\",\"face\"]}"));
            return 1;
        }

        if (topic == "mediapipe.set_options")
        {
            PublishEvent(deviceIndex, context, "pipeline.reconfigured", "{\"source\":\"camera0\"}");
            PublishChannel(deviceIndex, context, kChannelRpcRes, BuildRpcResponse(requestId, true, "{\"applied\":true,\"restartRequired\":false}"));
            return 1;
        }

        PublishChannel(
            deviceIndex,
            context,
            kChannelRpcRes,
            BuildRpcResponse(requestId, false, "null", "unsupported_topic", "unsupported mediapipe rpc topic"));
        return 0;
    }
}

IOUI_API DeviceInfo* __stdcall Initialize()
{
    g_deviceInfo.InputCount = static_cast<BYTE>(kDiCount);
    g_deviceInfo.OutputCount = 0;
    g_deviceInfo.AxisCount = static_cast<BYTE>(kAdCount);
    return &g_deviceInfo;
}

IOUI_API int __stdcall OpenDevice(uint8 deviceIndex)
{
    std::lock_guard<std::mutex> lock(g_contextsMutex);
    if (g_contexts.find(deviceIndex) != g_contexts.end())
    {
        return 1;
    }

    auto context = std::make_shared<DeviceContext>();
    context->running = true;
    UpdateSummary(*context);
    context->worker = std::thread(WorkerLoop, deviceIndex, context);
    g_contexts.insert(std::make_pair(deviceIndex, context));
    return 1;
}

IOUI_API int __stdcall CloseDevice(uint8 deviceIndex)
{
    std::shared_ptr<DeviceContext> context;
    {
        std::lock_guard<std::mutex> lock(g_contextsMutex);
        auto it = g_contexts.find(deviceIndex);
        if (it == g_contexts.end())
        {
            return 0;
        }

        context = it->second;
        g_contexts.erase(it);
    }

    context->running = false;
    if (context->worker.joinable())
    {
        context->worker.join();
    }
    return 1;
}

IOUI_API int __stdcall SetDeviceDO(uint8 deviceIndex, short* InDOStatus)
{
    const auto context = FindContext(deviceIndex);
    if (!context || !InDOStatus)
    {
        return 0;
    }

    return 1;
}

IOUI_API int __stdcall GetDeviceDO(uint8 deviceIndex, short* OutDOStatus)
{
    if (!OutDOStatus)
    {
        return 0;
    }
    std::memset(OutDOStatus, 0, sizeof(short) * kAdCount);
    return FindContext(deviceIndex) ? 1 : 0;
}

IOUI_API int __stdcall GetDeviceDI(uint8 deviceIndex, BYTE* OutDIStatus)
{
    const auto context = FindContext(deviceIndex);
    if (!context || !OutDIStatus)
    {
        return 0;
    }

    std::lock_guard<std::mutex> lock(context->mutex);
    std::memcpy(OutDIStatus, context->di, sizeof(context->di));
    return 1;
}

IOUI_API int __stdcall GetDeviceAD(uint8 deviceIndex, short* OutADStatus)
{
    const auto context = FindContext(deviceIndex);
    if (!context || !OutADStatus)
    {
        return 0;
    }

    std::lock_guard<std::mutex> lock(context->mutex);
    std::memcpy(OutADStatus, context->ad, sizeof(context->ad));
    return 1;
}

IOUI_API int __stdcall RefreshStreamingData(uint8 deviceIndex, BYTE* Data, unsigned int Size)
{
    return 0;
}

IOUI_API int __stdcall WritePluginChannel(uint8 deviceIndex, const char* channelName, const BYTE* data, unsigned int size)
{
    const auto context = FindContext(deviceIndex);
    if (!context || !channelName)
    {
        return 0;
    }

    if (std::strcmp(channelName, kChannelCapabilities) == 0)
    {
        return PublishChannel(deviceIndex, context, kChannelCapabilities, BuildCapabilitiesJson()) ? 1 : 0;
    }

    if (std::strcmp(channelName, kChannelRpcReq) == 0 && data && size > 0)
    {
        const std::string requestJson(reinterpret_cast<const char*>(data), reinterpret_cast<const char*>(data) + size);
        return HandleRpcRequest(deviceIndex, context, requestJson);
    }

    return 0;
}

IOUI_API int __stdcall SetPluginChannelDispatcher(uint8 deviceIndex, void* dispatcher, void* userData)
{
    const auto context = FindContext(deviceIndex);
    if (!context)
    {
        return 0;
    }

    std::lock_guard<std::mutex> lock(context->mutex);
    context->dispatcher = reinterpret_cast<DeviceContext::PluginChannelDispatcher>(dispatcher);
    context->dispatcherUserData = userData;
    return 1;
}
```

---

## 3. 这份骨架已经解决了什么

这份骨架已经把最容易先跑偏的几件事固定住了:

- `DeviceInfo` 的低维摘要边界
- 每个 `deviceIndex` 一份独立上下文
- 后台线程和宿主派发器的基础关系
- `_capabilities`、`_event`、`_rpc.req/_rpc.res` 的最小实现
- 连续帧与事件分离

它足够支撑你先在宿主侧完成:

- 打开设备
- 查询能力
- 绑定事件
- 接收一条 `sensor.pose.landmarks` 连续流
- 调用 `mediapipe.snapshot` / `mediapipe.set_options`

---

## 4. 真正接 MediaPipe 时要替换哪里

你后面接入真实 MediaPipe 时，优先替换这些点:

1. `WorkerLoop(...)`
   用真实相机采集、MediaPipe 推理和帧缓存逻辑替换当前假数据循环。

2. `BuildPoseFrameJson(...)`
   把当前硬编码 landmarks 替换成实际结果序列化。

3. `UpdateSummary(...)`
   把 `DI/AD` 的摘要值改成真实在线状态、人数、置信度、帧率。

4. `HandleRpcRequest(...)`
   把 `mediapipe.start / stop / set_options / snapshot` 真正接到你的运行时控制逻辑。

5. `BuildCapabilitiesJson()`
   把支持的 streams、schema、频率和 topics 改成真实值。

---

## 5. 当前骨架的边界

这是一份最小接入骨架，不包含以下内容:

- 真正的 MediaPipe SDK 初始化和资源释放
- JSON 库接入
- 多人跟踪 ID 管理
- 背压控制和帧丢弃策略优化
- 图像帧、mask、二进制 buffer 的传输
- 配置文件读取

如果要进入可发布版本，建议下一步至少补:

- 一个正式 JSON 序列化层
- latest-only 或 ring-buffer 策略
- 错误事件与重连状态机
- `sensor.hands.landmarks` 和 `sensor.face.blendshapes` 的真实实现
