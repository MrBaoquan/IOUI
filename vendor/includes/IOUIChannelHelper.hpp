#pragma once

#include <chrono>
#include <mutex>
#include <string>

#include "IOUI.h"

namespace ioui
{
    struct ReservedChannels
    {
        static constexpr const char* Capabilities = "_capabilities";
        static constexpr const char* Event = "_event";
        static constexpr const char* RpcRequest = "_rpc.req";
        static constexpr const char* RpcResponse = "_rpc.res";
    };

    inline long long NowUnixMs()
    {
        using namespace std::chrono;
        return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
    }

    inline std::string EscapeJsonString(const std::string& value)
    {
        std::string escaped;
        escaped.reserve(value.size() + 8);

        for (char ch : value)
        {
            switch (ch)
            {
            case '\\': escaped += "\\\\"; break;
            case '"': escaped += "\\\""; break;
            case '\b': escaped += "\\b"; break;
            case '\f': escaped += "\\f"; break;
            case '\n': escaped += "\\n"; break;
            case '\r': escaped += "\\r"; break;
            case '\t': escaped += "\\t"; break;
            default: escaped.push_back(ch); break;
            }
        }

        return escaped;
    }

    inline std::string BuildEventEnvelopeText(const std::string& eventName, const std::string& payloadJson, long long timestampMs = 0)
    {
        const long long ts = timestampMs > 0 ? timestampMs : NowUnixMs();
        const std::string payload = payloadJson.empty() ? "null" : payloadJson;

        return std::string("{\"name\":\"")
            + EscapeJsonString(eventName)
            + "\",\"timestampMs\":"
            + std::to_string(ts)
            + ",\"payload\":"
            + payload
            + "}";
    }

    inline std::string BuildRpcResponseText(
        const std::string& requestId,
        bool ok,
        const std::string& payloadJson,
        const std::string& contentType = "application/json",
        const std::string& errorCode = std::string(),
        const std::string& errorMessage = std::string())
    {
        const std::string payload = ok && !payloadJson.empty() ? payloadJson : "null";
        std::string response = std::string("{\"requestId\":\"")
            + EscapeJsonString(requestId)
            + "\",\"ok\":"
            + (ok ? "true" : "false")
            + ",\"contentType\":\""
            + EscapeJsonString(contentType)
            + "\",\"payload\":"
            + payload;

        if (!errorCode.empty())
        {
            response += ",\"errorCode\":\"" + EscapeJsonString(errorCode) + "\"";
        }
        if (!errorMessage.empty())
        {
            response += ",\"errorMessage\":\"" + EscapeJsonString(errorMessage) + "\"";
        }

        response += "}";
        return response;
    }

    inline std::string BuildMessageEnvelopeText(
        const std::string& messageName,
        const std::string& payloadJson,
        const std::string& contentType = "application/json",
        long long timestampMs = 0)
    {
        const long long ts = timestampMs > 0 ? timestampMs : NowUnixMs();
        const std::string payload = payloadJson.empty() ? "null" : payloadJson;

        return std::string("{\"name\":\"")
            + EscapeJsonString(messageName)
            + "\",\"contentType\":\""
            + EscapeJsonString(contentType)
            + "\",\"timestampMs\":"
            + std::to_string(ts)
            + ",\"payload\":"
            + payload
            + "}";
    }

    class PluginChannelBinding
    {
    public:
        using Dispatcher = PluginChannelDispatcher;

        int SetDispatcher(Dispatcher dispatcher, void* userData)
        {
            std::lock_guard<std::mutex> lock(mutex_);
            dispatcher_ = dispatcher;
            userData_ = userData;
            return 1;
        }

        bool HasDispatcher() const
        {
            std::lock_guard<std::mutex> lock(mutex_);
            return dispatcher_ != nullptr;
        }

        int Dispatch(uint8 deviceIndex, const char* channelName, const BYTE* data, unsigned int size) const
        {
            // Never invoke foreign host code while holding the dispatcher mutex. The
            // callback may re-enter SetDispatcher/teardown paths; copying the function
            // pointer and user data first avoids lock inversion and lifetime races.
            Dispatcher dispatcher = nullptr;
            void* userData = nullptr;
            {
                std::lock_guard<std::mutex> lock(mutex_);
                dispatcher = dispatcher_;
                userData = userData_;
            }
            if (!dispatcher || !channelName || !data || size == 0)
            {
                return 0;
            }

            dispatcher(deviceIndex, channelName, data, size, userData);
            return 1;
        }

        int DispatchText(uint8 deviceIndex, const char* channelName, const std::string& payload) const
        {
            if (!channelName || payload.empty())
            {
                return 0;
            }

            return Dispatch(
                deviceIndex,
                channelName,
                reinterpret_cast<const BYTE*>(payload.data()),
                static_cast<unsigned int>(payload.size()));
        }

        int DispatchEventJson(uint8 deviceIndex, const std::string& eventName, const std::string& payloadJson, long long timestampMs = 0) const
        {
            return DispatchText(deviceIndex, ReservedChannels::Event, BuildEventEnvelopeText(eventName, payloadJson, timestampMs));
        }

        int DispatchRpcResponseJson(
            uint8 deviceIndex,
            const std::string& requestId,
            bool ok,
            const std::string& payloadJson,
            const std::string& errorCode = std::string(),
            const std::string& errorMessage = std::string()) const
        {
            return DispatchText(
                deviceIndex,
                ReservedChannels::RpcResponse,
                BuildRpcResponseText(requestId, ok, payloadJson, "application/json", errorCode, errorMessage));
        }

        int DispatchMessageJson(
            uint8 deviceIndex,
            const std::string& messageName,
            const std::string& payloadJson,
            const std::string& contentType = "application/json",
            long long timestampMs = 0) const
        {
            return DispatchText(
                deviceIndex,
                messageName.c_str(),
                BuildMessageEnvelopeText(messageName, payloadJson, contentType, timestampMs));
        }

    private:
        mutable std::mutex mutex_;
        Dispatcher dispatcher_ = nullptr;
        void* userData_ = nullptr;
    };

    inline std::string BytesToString(const BYTE* data, unsigned int size)
    {
        if (!data || size == 0)
        {
            return std::string();
        }

        return std::string(reinterpret_cast<const char*>(data), reinterpret_cast<const char*>(data) + size);
    }

    inline bool IsReservedChannel(const char* channelName)
    {
        if (!channelName)
        {
            return false;
        }

        return std::string(channelName) == ReservedChannels::Capabilities
            || std::string(channelName) == ReservedChannels::Event
            || std::string(channelName) == ReservedChannels::RpcRequest
            || std::string(channelName) == ReservedChannels::RpcResponse;
    }
}