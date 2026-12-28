#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include "KmlDevice.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstring>
#include <sstream>
#include <utility>
#include <vector>

#include "IOUILog.hpp"

namespace
{
    uint64_t SteadyNowMs()
    {
        using namespace std::chrono;
        return static_cast<uint64_t>(
            duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
    }

    short ProjectToShort(float value)
    {
        if (!std::isfinite(value))
        {
            return 0;
        }
        const double rounded = value < 0.0f ? static_cast<double>(value) - 0.5 : static_cast<double>(value) + 0.5;
        return static_cast<short>(std::max(-32768.0, std::min(32767.0, rounded)));
    }

    short ProjectToShort(double value)
    {
        if (!std::isfinite(value))
        {
            return 0;
        }
        const double rounded = value < 0.0 ? value - 0.5 : value + 0.5;
        return static_cast<short>(std::max(-32768.0, std::min(32767.0, rounded)));
    }

    double ClampDouble(double value, double minimum, double maximum)
    {
        if (!std::isfinite(value))
        {
            return 0.0;
        }
        return std::max(minimum, std::min(maximum, value));
    }

    bool IsB0Line(const std::string& line)
    {
        if (line.size() < 3 || line[0] != ':')
        {
            return false;
        }
        const char command0 = static_cast<char>(std::toupper(static_cast<unsigned char>(line[1])));
        const char command1 = static_cast<char>(std::toupper(static_cast<unsigned char>(line[2])));
        return command0 == 'B' && command1 == '0';
    }

    std::string EscapeJson(const std::string& value)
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
}

namespace kml
{
    KmlDevice::KmlDevice(uint8_t deviceIndex, const KmlConfig& config)
        : deviceIndex_(deviceIndex)
        , config_(config)
    {
    }

    KmlDevice::~KmlDevice()
    {
        Stop();
    }

    void KmlDevice::SetEventSink(EventSink sink)
    {
        std::lock_guard<std::mutex> lock(sinkMutex_);
        eventSink_ = std::move(sink);
    }

    void KmlDevice::SetRawInSink(RawSink sink)
    {
        std::lock_guard<std::mutex> lock(sinkMutex_);
        rawInSink_ = std::move(sink);
    }

    bool KmlDevice::Start()
    {
        if (running_.load())
        {
            return true;
        }

        if (!SocketRuntime::Ensure())
        {
            IOUI_LOGE("MP-KML[%u] socket runtime init failed", static_cast<unsigned>(deviceIndex_));
            return false;
        }

        commandSocket_.reset(new TcpClient());
        statusSocket_.reset();

        if (config_.statusMode == "server")
        {
            listener_.reset(new TcpListener());
            if (!listener_->Listen(config_.listenIp, config_.statusPort))
            {
                IOUI_LOGE(
                    "MP-KML[%u] status listener bind failed on %s:%u",
                    static_cast<unsigned>(deviceIndex_),
                    config_.listenIp.c_str(),
                    static_cast<unsigned>(config_.statusPort));
                listener_.reset();
                commandSocket_.reset();
                return false;
            }
            IOUI_LOGI(
                "MP-KML[%u] status listening on %s:%u",
                static_cast<unsigned>(deviceIndex_),
                config_.listenIp.c_str(),
                static_cast<unsigned>(config_.statusPort));
        }

        {
            std::lock_guard<std::mutex> lock(stateMutex_);
            commandConnected_ = false;
            statusConnected_ = false;
            commandFault_ = false;
            statusFault_ = false;
            parseFault_ = false;
            alarmActive_ = false;
            hasFeedback_ = false;
            lastFeedbackMs_ = 0;
            statusLinkSinceMs_ = 0;
            lastSendMs_ = 0;
            homed_ = false;
            inMotion_ = false;
            atTarget_ = false;
            motionHoldUntilMs_ = 0;
            consecutiveParseErrors_ = 0;
            nextCommandReconnectMs_ = 0;
            nextStatusReconnectMs_ = 0;
            directHoldUntilMs_ = 0;
            resetHeld_ = false;
            resetFrameSent_ = false;
            pendingOpenReset_ = config_.resetOnOpen;
            resetState_ = config_.resetOnOpen ? "pending" : "idle";
            lastClampLogMs_ = 0;
            lastConnectFailureLogMs_ = 0;
            lastPublishedState_.clear();
            lastStatePublishMs_ = 0;
            rxBuffer_.clear();

            homing_ = false;
            resetDeadlineMs_ = 0;
        }

        stop_.store(false);
        running_.store(true);
        senderThread_ = std::thread(&KmlDevice::SenderLoop, this);
        statusThread_ = std::thread(&KmlDevice::StatusLoop, this);

        IOUI_LOGI(
            "MP-KML[%u] started: command=%s:%u status_mode=%s status_port=%u interval=%dms",
            static_cast<unsigned>(deviceIndex_),
            config_.remoteIp.c_str(),
            static_cast<unsigned>(config_.commandPort),
            config_.statusMode.c_str(),
            static_cast<unsigned>(config_.statusPort),
            config_.sendIntervalMs);
        return true;
    }

    void KmlDevice::Stop()
    {
        if (!running_.exchange(false))
        {
            return;
        }

        if (config_.closeAction == "level" && commandSocket_ && commandSocket_->IsOpen())
        {
            // 只有显式配置时才补发水平帧; 默认不主动改变平台姿态。
            std::lock_guard<std::mutex> lock(sendMutex_);
            PoseCommand level;
            commandSocket_->SendAll(FormatPoseFrame(level));
        }

        stop_.store(true);
        wake_.notify_all();

        if (senderThread_.joinable())
        {
            senderThread_.join();
        }
        if (statusThread_.joinable())
        {
            statusThread_.join();
        }

        if (commandSocket_)
        {
            commandSocket_->Close();
            commandSocket_.reset();
        }
        if (statusSocket_)
        {
            statusSocket_->Close();
            statusSocket_.reset();
        }
        if (listener_)
        {
            listener_->Close();
            listener_.reset();
        }

        {
            std::lock_guard<std::mutex> lock(stateMutex_);
            commandConnected_ = false;
            statusConnected_ = false;
            homing_ = false;
        }

        IOUI_LOGI("MP-KML[%u] stopped", static_cast<unsigned>(deviceIndex_));
    }

    void KmlDevice::ApplyDOF(const float* values, int count)
    {
        bool triggerReset = false;

        {
            std::lock_guard<std::mutex> lock(stateMutex_);

            for (int index = 0; index < 16; ++index)
            {
                float value = (values && index < count) ? values[index] : 0.0f;
                if (!std::isfinite(value))
                {
                    value = 0.0f;
                }
                doFloat_[static_cast<size_t>(index)] = value;
                doShort_[static_cast<size_t>(index)] = ProjectToShort(value);
            }

            const bool resetNow = values && count > 9 && values[9] != 0.0f;
            if (resetNow && !resetHeld_)
            {
                triggerReset = true;
            }
            resetHeld_ = resetNow;

            double pitch = (values && count > 1) ? static_cast<double>(values[1]) : 0.0;
            double roll = (values && count > 3) ? static_cast<double>(values[3]) : 0.0;
            double z = (values && count > 6) ? static_cast<double>(values[6]) : 0.0;

            if (!std::isfinite(pitch)) pitch = 0.0;
            if (!std::isfinite(roll)) roll = 0.0;
            if (!std::isfinite(z)) z = 0.0;

            if (config_.invertPitch) pitch = -pitch;
            if (config_.invertRoll) roll = -roll;
            if (config_.invertZ) z = -z;

            const double clampedPitch = ClampDouble(pitch, -config_.limPitchDeg, config_.limPitchDeg);
            const double clampedRoll = ClampDouble(roll, -config_.limRollDeg, config_.limRollDeg);
            const double clampedZ = ClampDouble(z, -config_.limZMm, config_.limZMm);

            if (clampedPitch != pitch) LogClampLocked("pitch", pitch, clampedPitch);
            if (clampedRoll != roll) LogClampLocked("roll", roll, clampedRoll);
            if (clampedZ != z) LogClampLocked("z", z, clampedZ);

            targetPitchDeg_ = clampedPitch;
            targetRollDeg_ = clampedRoll;
            targetZMm_ = clampedZ;
        }

        wake_.notify_all();

        if (triggerReset)
        {
            RequestReset("do");
        }
    }

    void KmlDevice::ApplyDO(const short* values, int count)
    {
        std::array<float, 16> converted{};
        for (int index = 0; index < 16; ++index)
        {
            converted[static_cast<size_t>(index)] =
                (values && index < count) ? static_cast<float>(values[index]) : 0.0f;
        }
        ApplyDOF(converted.data(), static_cast<int>(converted.size()));
    }

    void KmlDevice::GetDOShort(short* out) const
    {
        if (!out)
        {
            return;
        }
        std::lock_guard<std::mutex> lock(stateMutex_);
        std::memcpy(out, doShort_.data(), sizeof(short) * doShort_.size());
    }

    void KmlDevice::GetDOFloat(float* out) const
    {
        if (!out)
        {
            return;
        }
        std::lock_guard<std::mutex> lock(stateMutex_);
        std::memcpy(out, doFloat_.data(), sizeof(float) * doFloat_.size());
    }

    bool KmlDevice::StatusAliveLocked(uint64_t nowMs) const
    {
        if (!hasFeedback_ || lastFeedbackMs_ == 0 || nowMs < lastFeedbackMs_)
        {
            return false;
        }
        return (nowMs - lastFeedbackMs_) <= static_cast<uint64_t>(config_.statusTimeoutMs);
    }

    void KmlDevice::GetDI(uint8_t* out) const
    {
        if (!out)
        {
            return;
        }

        std::memset(out, 0, 48);
        std::lock_guard<std::mutex> lock(stateMutex_);
        const uint64_t now = SteadyNowMs();
        const bool statusAlive = StatusAliveLocked(now);

        out[0] = (commandConnected_ && (!config_.requireStatusFeedback || statusAlive)) ? 1 : 0;
        out[4] = alarmActive_ ? 1 : 0;
        out[5] = (commandFault_ || statusFault_ || parseFault_) ? 1 : 0;
        out[6] = (hasFeedback_ && homed_) ? 1 : 0;
        out[7] = (homing_ || inMotion_) ? 1 : 0;
        out[44] = (hasFeedback_ && atTarget_ && !homing_) ? 1 : 0;
        out[45] = (hasFeedback_ && inMotion_) ? 1 : 0;
        out[46] = statusAlive ? 1 : 0;
    }

    void KmlDevice::GetAD(short* out) const
    {
        if (!out)
        {
            return;
        }

        std::memset(out, 0, sizeof(short) * 51);
        std::lock_guard<std::mutex> lock(stateMutex_);
        if (!hasFeedback_)
        {
            return;
        }

        const double mean = (actualH_[0] + actualH_[1] + actualH_[2]) / 3.0;
        out[5] = ProjectToShort(mean - HomeMeanLocked());
        out[48] = ProjectToShort(actualH_[0] * 10.0);
        out[49] = ProjectToShort(actualH_[1] * 10.0);
        out[50] = ProjectToShort(actualH_[2] * 10.0);
    }

    bool KmlDevice::RequestReset(const char* source)
    {
        bool started = false;
        {
            std::lock_guard<std::mutex> lock(stateMutex_);
            if (!homing_)
            {
                homing_ = true;
                resetFrameSent_ = false;
                resetState_ = "homing";
                resetDeadlineMs_ = SteadyNowMs() + static_cast<uint64_t>(config_.resetTimeoutMs);
                if (!source || std::strcmp(source, "open") != 0)
                {
                    // 显式 reset 已覆盖“打开即回中”，避免连接后再补一次。
                    pendingOpenReset_ = false;
                }
                started = true;
            }
        }

        if (started)
        {
            const std::string sourceText = (source && *source) ? source : "unknown";
            IOUI_LOGI("MP-KML[%u] reset start (%s)", static_cast<unsigned>(deviceIndex_), sourceText.c_str());
            DispatchEvent("reset.started", std::string("{\"source\":\"") + EscapeJson(sourceText) + "\"}");
            PublishState(true);
            wake_.notify_all();
        }
        return true;
    }

    bool KmlDevice::SendPositionOnce(const double heightsMm[3], std::string* error)
    {
        if (error)
        {
            error->clear();
        }
        if (!config_.enableDirectPosition)
        {
            if (error) *error = "direct_position_disabled";
            return false;
        }
        if (!heightsMm)
        {
            if (error) *error = "null_heights";
            return false;
        }

        {
            std::lock_guard<std::mutex> lock(stateMutex_);
            if (homing_)
            {
                if (error) *error = "homing_in_progress";
                return false;
            }
        }

        double clamped[3];
        for (int index = 0; index < 3; ++index)
        {
            clamped[index] = ClampDouble(heightsMm[index], 0.0, 100.0);
        }

        {
            std::lock_guard<std::mutex> lock(stateMutex_);
            directHoldH_[0] = clamped[0];
            directHoldH_[1] = clamped[1];
            directHoldH_[2] = clamped[2];
            directHoldUntilMs_ = SteadyNowMs() + 500;
        }

        const bool sent = SendRawFrame(FormatPositionFrame(clamped), error);
        if (sent)
        {
            IOUI_LOGW(
                "MP-KML[%u] direct position (commissioning): %.1f,%.1f,%.1f",
                static_cast<unsigned>(deviceIndex_),
                clamped[0],
                clamped[1],
                clamped[2]);
        }
        return sent;
    }

    bool KmlDevice::SendRawFrame(const std::string& frame, std::string* error)
    {
        if (error)
        {
            error->clear();
        }
        if (frame.empty())
        {
            if (error) *error = "empty_frame";
            return false;
        }

        std::string payload = frame;
        if (payload.back() != '\n')
        {
            payload += "\r\n";
        }
        if (payload.size() > 64)
        {
            if (error) *error = "frame_too_long";
            return false;
        }

        std::lock_guard<std::mutex> lock(sendMutex_);
        if (!commandSocket_ || !commandSocket_->IsOpen())
        {
            if (error) *error = "not_connected";
            return false;
        }
        if (commandSocket_->SendAll(payload) < 0)
        {
            if (error) *error = "send_failed";
            return false;
        }
        return true;
    }

    std::string KmlDevice::BuildStateJson() const
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        return BuildStateJsonLocked();
    }

    std::string KmlDevice::CurrentStateLocked() const
    {
        if (commandFault_ || statusFault_ || parseFault_)
        {
            return "fault";
        }
        if (homing_)
        {
            return "homing";
        }
        if (inMotion_)
        {
            return "moving";
        }
        if (atTarget_)
        {
            return "at_target";
        }
        return "idle";
    }

    double KmlDevice::HomeMeanLocked() const
    {
        return (config_.resetHomeMm[0] + config_.resetHomeMm[1] + config_.resetHomeMm[2]) / 3.0;
    }

    std::string KmlDevice::BuildStateJsonLocked() const
    {
        const uint64_t now = SteadyNowMs();
        const double mean = (actualH_[0] + actualH_[1] + actualH_[2]) / 3.0;
        const double z = hasFeedback_ ? (mean - HomeMeanLocked()) : 0.0;
        const long long feedbackAge = hasFeedback_
            ? static_cast<long long>(now >= lastFeedbackMs_ ? now - lastFeedbackMs_ : 0)
            : -1;
        const long long sendAge = lastSendMs_ > 0
            ? static_cast<long long>(now >= lastSendMs_ ? now - lastSendMs_ : 0)
            : -1;

        std::ostringstream oss;
        oss << "{";
        oss << "\"deviceIndex\":" << static_cast<unsigned>(deviceIndex_);
        oss << ",\"state\":\"" << CurrentStateLocked() << "\"";
        oss << ",\"commandLink\":\"" << (commandConnected_ ? "connected" : "disconnected") << "\"";
        oss << ",\"statusLink\":\"" << (statusConnected_ ? "connected" : "disconnected") << "\"";
        oss << ",\"statusAlive\":" << (StatusAliveLocked(now) ? "true" : "false");
        oss << ",\"h\":["
            << FormatFixed(actualH_[0], 2) << ","
            << FormatFixed(actualH_[1], 2) << ","
            << FormatFixed(actualH_[2], 2) << "]";
        oss << ",\"z\":" << FormatFixed(z, 2);
        oss << ",\"target\":{\"pitch\":" << FormatFixed(targetPitchDeg_, 2)
            << ",\"roll\":" << FormatFixed(targetRollDeg_, 2)
            << ",\"z\":" << FormatFixed(targetZMm_, 1) << "}";
        oss << ",\"homed\":" << (hasFeedback_ && homed_ ? "true" : "false");
        oss << ",\"homing\":" << (homing_ ? "true" : "false");
        oss << ",\"inMotion\":" << (inMotion_ ? "true" : "false");
        oss << ",\"atTarget\":" << (atTarget_ ? "true" : "false");
        oss << ",\"reset\":\"" << resetState_ << "\"";
        oss << ",\"feedbackAgeMs\":" << feedbackAge;
        oss << ",\"lastSendAgeMs\":" << sendAge;
        oss << ",\"alarm\":" << (alarmActive_ ? "true" : "false");
        oss << ",\"faults\":[";

        bool firstFault = true;
        auto appendFault = [&oss, &firstFault](const char* name) {
            if (!firstFault)
            {
                oss << ',';
            }
            firstFault = false;
            oss << '"' << name << '"';
        };
        if (commandFault_) appendFault("command_link");
        if (statusFault_) appendFault("status_timeout");
        if (parseFault_) appendFault("parse_error");

        oss << "]}";
        return oss.str();
    }

    void KmlDevice::PublishState(bool force)
    {
        std::string payload;
        {
            std::lock_guard<std::mutex> lock(stateMutex_);
            const uint64_t now = SteadyNowMs();
            const std::string state = CurrentStateLocked();
            const uint64_t intervalMs = 1000ULL / static_cast<uint64_t>(std::max(1, config_.stateEventHz));

            if (!force
                && state == lastPublishedState_
                && lastStatePublishMs_ > 0
                && now >= lastStatePublishMs_
                && (now - lastStatePublishMs_) < intervalMs)
            {
                return;
            }

            lastPublishedState_ = state;
            lastStatePublishMs_ = now;
            payload = BuildStateJsonLocked();
        }
        DispatchEvent("motion.state", payload);
    }

    void KmlDevice::DispatchEvent(const std::string& eventName, const std::string& payloadJson)
    {
        EventSink sink;
        {
            std::lock_guard<std::mutex> lock(sinkMutex_);
            sink = eventSink_;
        }
        if (sink)
        {
            sink(eventName, payloadJson);
        }
    }

    void KmlDevice::DispatchRawIn(const std::string& line)
    {
        RawSink sink;
        {
            std::lock_guard<std::mutex> lock(sinkMutex_);
            sink = rawInSink_;
        }
        if (sink)
        {
            sink(line);
        }
    }

    void KmlDevice::NotifyConnectionChanged()
    {
        std::string payload;
        {
            std::lock_guard<std::mutex> lock(stateMutex_);
            payload = std::string("{\"command\":\"") + (commandConnected_ ? "connected" : "disconnected")
                + "\",\"status\":\""
                + (statusConnected_ ? "connected" : (config_.statusMode == "server" ? "listening" : "disconnected"))
                + "\",\"remote\":\"" + EscapeJson(config_.remoteIp) + ":"
                + std::to_string(static_cast<unsigned>(config_.commandPort)) + "\"}";
        }
        DispatchEvent("connection.changed", payload);
        PublishState(true);
    }

    void KmlDevice::LogClampLocked(const char* axis, double requested, double applied)
    {
        const uint64_t now = SteadyNowMs();
        if (lastClampLogMs_ > 0 && now >= lastClampLogMs_ && (now - lastClampLogMs_) < 1000)
        {
            return;
        }
        lastClampLogMs_ = now;
        IOUI_LOGW(
            "MP-KML[%u] %s clamped %.3f -> %.3f",
            static_cast<unsigned>(deviceIndex_),
            axis,
            requested,
            applied);
    }

    bool KmlDevice::EnsureCommandConnected()
    {
        if (commandSocket_ && commandSocket_->IsOpen())
        {
            return true;
        }

        const uint64_t now = SteadyNowMs();
        {
            std::lock_guard<std::mutex> lock(stateMutex_);
            if (now < nextCommandReconnectMs_)
            {
                return false;
            }
        }

        const bool connected = commandSocket_
            && commandSocket_->Connect(config_.remoteIp, config_.commandPort, config_.connectTimeoutMs);

        bool firstFault = false;
        bool startOpenReset = false;
        {
            std::lock_guard<std::mutex> lock(stateMutex_);
            commandConnected_ = connected;
            if (connected)
            {
                commandFault_ = false;
                nextCommandReconnectMs_ = 0;
                if (pendingOpenReset_)
                {
                    pendingOpenReset_ = false;
                    startOpenReset = true;
                }
            }
            else
            {
                if (!commandFault_)
                {
                    commandFault_ = true;
                    firstFault = true;
                }
                nextCommandReconnectMs_ = SteadyNowMs() + static_cast<uint64_t>(config_.reconnectIntervalMs);
            }
        }

        if (connected)
        {
            IOUI_LOGI(
                "MP-KML[%u] command link connected to %s:%u",
                static_cast<unsigned>(deviceIndex_),
                config_.remoteIp.c_str(),
                static_cast<unsigned>(config_.commandPort));
            NotifyConnectionChanged();
            if (startOpenReset)
            {
                // reset_on_open 不在 OpenDevice 时倒计时, 而是等命令链路真正连上后再发 A1,
                // 避免"游戏先启动、平台后启动"时回中在无链路状态下超时。
                RequestReset("open");
            }
        }
        else if (firstFault)
        {
            const uint64_t logNow = SteadyNowMs();
            bool shouldLog = false;
            {
                std::lock_guard<std::mutex> lock(stateMutex_);
                if (lastConnectFailureLogMs_ == 0 || (logNow - lastConnectFailureLogMs_) >= 10000)
                {
                    lastConnectFailureLogMs_ = logNow;
                    shouldLog = true;
                }
            }
            if (shouldLog)
            {
                IOUI_LOGW(
                    "MP-KML[%u] command connect failed to %s:%u (retry every %dms)",
                    static_cast<unsigned>(deviceIndex_),
                    config_.remoteIp.c_str(),
                    static_cast<unsigned>(config_.commandPort),
                    config_.reconnectIntervalMs);
            }
            DispatchEvent("alarm", "{\"code\":\"command_connect_failed\"}");
            NotifyConnectionChanged();
        }

        return connected;
    }

    void KmlDevice::SenderLoop()
    {
        auto nextTick = std::chrono::steady_clock::now();
        const int intervalMs = std::max(20, config_.sendIntervalMs);

        while (!stop_.load())
        {
            CheckResetTimeout();

            if (EnsureCommandConnected())
            {
                std::string frame;
                bool homingFrame = false;
                {
                    std::lock_guard<std::mutex> lock(stateMutex_);
                    const uint64_t now = SteadyNowMs();
                    if (homing_)
                    {
                        frame = FormatPositionFrame(config_.resetHomeMm);
                        homingFrame = true;
                    }
                    else if (now < directHoldUntilMs_)
                    {
                        frame = FormatPositionFrame(directHoldH_);
                    }
                    else
                    {
                        PoseCommand command;
                        command.pitchDeg = targetPitchDeg_;
                        command.rollDeg = targetRollDeg_;
                        command.zMm = targetZMm_;
                        frame = FormatPoseFrame(command);
                    }
                    lastSendMs_ = now;
                }

                int sent = -1;
                {
                    std::lock_guard<std::mutex> lock(sendMutex_);
                    sent = commandSocket_ ? commandSocket_->SendAll(frame) : -1;
                }

                if (sent >= 0 && homingFrame)
                {
                    // 只有 A1 真正写到 TCP 后才允许 B0 判定回中完成,
                    // 避免链路断开时"平台本来就在中位"被误判为回中成功。
                    std::lock_guard<std::mutex> lock(stateMutex_);
                    resetFrameSent_ = true;
                }

                if (sent < 0)
                {
                    bool firstFault = false;
                    {
                        std::lock_guard<std::mutex> lock(stateMutex_);
                        commandConnected_ = false;
                        if (!commandFault_)
                        {
                            commandFault_ = true;
                            firstFault = true;
                        }
                        nextCommandReconnectMs_ = SteadyNowMs() + static_cast<uint64_t>(config_.reconnectIntervalMs);
                    }

                    {
                        std::lock_guard<std::mutex> lock(sendMutex_);
                        if (commandSocket_)
                        {
                            commandSocket_->Close();
                        }
                    }

                    IOUI_LOGE("MP-KML[%u] command send failed", static_cast<unsigned>(deviceIndex_));
                    if (firstFault)
                    {
                        DispatchEvent("alarm", "{\"code\":\"command_send_failed\"}");
                        NotifyConnectionChanged();
                    }
                }
            }

            nextTick += std::chrono::milliseconds(intervalMs);
            const auto now = std::chrono::steady_clock::now();
            if (nextTick < now)
            {
                nextTick = now + std::chrono::milliseconds(intervalMs);
            }

            std::unique_lock<std::mutex> lock(wakeMutex_);
            wake_.wait_until(lock, nextTick, [this]() { return stop_.load(); });
        }
    }

    void KmlDevice::StatusLoop()
    {
        while (!stop_.load())
        {
            const uint64_t now = SteadyNowMs();

            if (config_.statusMode == "client")
            {
                if (!statusSocket_ || !statusSocket_->IsOpen())
                {
                    bool shouldConnect = false;
                    {
                        std::lock_guard<std::mutex> lock(stateMutex_);
                        shouldConnect = now >= nextStatusReconnectMs_;
                    }

                    if (shouldConnect)
                    {
                        if (!statusSocket_)
                        {
                            statusSocket_.reset(new TcpClient());
                        }

                        const bool connected = statusSocket_->Connect(
                            config_.remoteIp,
                            config_.statusPort,
                            config_.connectTimeoutMs);

                        bool firstFault = false;
                        {
                            std::lock_guard<std::mutex> lock(stateMutex_);
                            statusConnected_ = connected;
                            statusLinkSinceMs_ = now;
                            if (connected)
                            {
                                statusFault_ = false;
                                nextStatusReconnectMs_ = 0;
                            }
                            else
                            {
                                if (!statusFault_)
                                {
                                    statusFault_ = true;
                                    firstFault = true;
                                }
                                nextStatusReconnectMs_ = SteadyNowMs() + static_cast<uint64_t>(config_.reconnectIntervalMs);
                            }
                        }

                        if (connected)
                        {
                            IOUI_LOGI(
                                "MP-KML[%u] status link connected to %s:%u",
                                static_cast<unsigned>(deviceIndex_),
                                config_.remoteIp.c_str(),
                                static_cast<unsigned>(config_.statusPort));
                            NotifyConnectionChanged();
                        }
                        else if (firstFault)
                        {
                            IOUI_LOGW(
                                "MP-KML[%u] status connect failed to %s:%u",
                                static_cast<unsigned>(deviceIndex_),
                                config_.remoteIp.c_str(),
                                static_cast<unsigned>(config_.statusPort));
                            DispatchEvent("alarm", "{\"code\":\"status_connect_failed\"}");
                            NotifyConnectionChanged();
                        }
                    }
                }
            }
            else if (!statusSocket_ || !statusSocket_->IsOpen())
            {
                if (listener_)
                {
                    std::unique_ptr<TcpClient> client = listener_->Accept(200);
                    if (client)
                    {
                        statusSocket_ = std::move(client);
                        {
                            std::lock_guard<std::mutex> lock(stateMutex_);
                            statusConnected_ = true;
                            statusLinkSinceMs_ = SteadyNowMs();
                        }
                        IOUI_LOGI("MP-KML[%u] status peer accepted", static_cast<unsigned>(deviceIndex_));
                        NotifyConnectionChanged();
                    }
                }
            }

            int received = 0;
            if (statusSocket_ && statusSocket_->IsOpen())
            {
                char buffer[512];
                received = statusSocket_->Receive(buffer, static_cast<int>(sizeof(buffer)));
                if (received > 0)
                {
                    ProcessIncoming(buffer, static_cast<size_t>(received));
                }
                else if (received < 0)
                {
                    statusSocket_->Close();
                    bool firstFault = false;
                    {
                        std::lock_guard<std::mutex> lock(stateMutex_);
                        statusConnected_ = false;
                        homed_ = false;
                        inMotion_ = false;
                        atTarget_ = false;
                        if (!statusFault_)
                        {
                            statusFault_ = true;
                            firstFault = true;
                        }
                    }
                    IOUI_LOGW("MP-KML[%u] status link closed", static_cast<unsigned>(deviceIndex_));
                    if (firstFault)
                    {
                        DispatchEvent("alarm", "{\"code\":\"status_link_closed\"}");
                    }
                    NotifyConnectionChanged();
                }
            }

            if (CheckStatusTimeout() && statusSocket_)
            {
                // 超时后主动断开, 让 server 模式重新 accept / client 模式重新 connect,
                // 避免半死连接占住唯一的状态链路。
                statusSocket_->Close();
            }
            CheckResetTimeout();
            {
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
        }
    }

    void KmlDevice::ProcessIncoming(const char* data, size_t size)
    {
        if (!data || size == 0)
        {
            return;
        }

        rxBuffer_.append(data, size);
        if (rxBuffer_.size() > 8192)
        {
            IOUI_LOGW("MP-KML[%u] inbound buffer overflow, dropped", static_cast<unsigned>(deviceIndex_));
            rxBuffer_.clear();
            return;
        }

        while (true)
        {
            const size_t delimiter = rxBuffer_.find_first_of("\r\n");
            if (delimiter == std::string::npos)
            {
                break;
            }

            std::string line = rxBuffer_.substr(0, delimiter);
            size_t eraseCount = 1;
            if (rxBuffer_[delimiter] == '\r'
                && (delimiter + 1) < rxBuffer_.size()
                && rxBuffer_[delimiter + 1] == '\n')
            {
                eraseCount = 2;
            }
            rxBuffer_.erase(0, delimiter + eraseCount);

            if (!line.empty())
            {
                HandleLine(line);
            }
        }
    }

    void KmlDevice::HandleLine(const std::string& line)
    {
        if (config_.emitIn)
        {
            DispatchRawIn(line);
        }

        CylinderFeedback feedback;
        std::string error;
        if (TryParseFeedbackLine(line, &feedback, &error))
        {
            HandleFeedback(feedback);
            return;
        }

        if (IsB0Line(line))
        {
            bool firstFault = false;
            {
                std::lock_guard<std::mutex> lock(stateMutex_);
                ++consecutiveParseErrors_;
                if (consecutiveParseErrors_ >= 3 && !parseFault_)
                {
                    parseFault_ = true;
                    firstFault = true;
                }
            }

            if (firstFault)
            {
                IOUI_LOGE(
                    "MP-KML[%u] B0 parse failed repeatedly: %s (line=%s)",
                    static_cast<unsigned>(deviceIndex_),
                    error.c_str(),
                    line.c_str());
                DispatchEvent(
                    "alarm",
                    std::string("{\"code\":\"parse_error\",\"message\":\"") + EscapeJson(error) + "\"}");
                PublishState(true);
            }
            else
            {
                IOUI_LOGD(
                    "MP-KML[%u] B0 parse error: %s (line=%s)",
                    static_cast<unsigned>(deviceIndex_),
                    error.c_str(),
                    line.c_str());
            }
            return;
        }

        IOUI_LOGD("MP-KML[%u] ignore inbound line: %s", static_cast<unsigned>(deviceIndex_), line.c_str());
    }

    void KmlDevice::HandleFeedback(const CylinderFeedback& feedback)
    {
        std::vector<std::pair<std::string, std::string>> events;
        bool stateChanged = false;

        {
            std::lock_guard<std::mutex> lock(stateMutex_);
            const uint64_t now = SteadyNowMs();

            double maxDelta = 0.0;
            for (int index = 0; index < 3; ++index)
            {
                if (hasFeedback_)
                {
                    maxDelta = std::max(maxDelta, std::fabs(feedback.heightMm[index] - prevH_[index]));
                }
                prevH_[index] = feedback.heightMm[index];
                actualH_[index] = feedback.heightMm[index];
            }

            hasFeedback_ = true;
            lastFeedbackMs_ = now;
            statusConnected_ = true;
            consecutiveParseErrors_ = 0;
            statusFault_ = false;
            parseFault_ = false;

            if (maxDelta > config_.motionEpsilonMm)
            {
                motionHoldUntilMs_ = now + static_cast<uint64_t>(std::max(0, config_.motionHoldMs));
            }
            inMotion_ = now < motionHoldUntilMs_;

            double homeError = 0.0;
            for (int index = 0; index < 3; ++index)
            {
                homeError = std::max(homeError, std::fabs(feedback.heightMm[index] - config_.resetHomeMm[index]));
            }
            homed_ = homeError <= config_.homeToleranceMm;

            const double mean = (feedback.heightMm[0] + feedback.heightMm[1] + feedback.heightMm[2]) / 3.0;
            const double targetMean = HomeMeanLocked() + targetZMm_;
            atTarget_ = !inMotion_ && std::fabs(mean - targetMean) <= config_.homeToleranceMm;

            if (homing_ && homed_ && resetFrameSent_)
            {
                homing_ = false;
                resetState_ = "completed";
                alarmActive_ = false;
                stateChanged = true;

                std::ostringstream payload;
                payload << "{\"h\":["
                    << FormatFixed(feedback.heightMm[0], 2) << ","
                    << FormatFixed(feedback.heightMm[1], 2) << ","
                    << FormatFixed(feedback.heightMm[2], 2) << "]}";
                events.push_back(std::make_pair(std::string("reset.completed"), payload.str()));
            }
        }

        for (const auto& eventInfo : events)
        {
            DispatchEvent(eventInfo.first, eventInfo.second);
        }
        PublishState(stateChanged);
    }

    bool KmlDevice::CheckStatusTimeout()
    {
        bool timedOut = false;
        bool firstFault = false;

        {
            std::lock_guard<std::mutex> lock(stateMutex_);
            const uint64_t now = SteadyNowMs();
            if (statusConnected_)
            {
                const uint64_t reference = std::max(lastFeedbackMs_, statusLinkSinceMs_);
                if (reference > 0
                    && now >= reference
                    && (now - reference) > static_cast<uint64_t>(config_.statusTimeoutMs))
                {
                    statusConnected_ = false;
                    homed_ = false;
                    inMotion_ = false;
                    atTarget_ = false;
                    if (!statusFault_)
                    {
                        statusFault_ = true;
                        firstFault = true;
                    }
                    timedOut = true;
                }
            }
        }

        if (timedOut)
        {
            IOUI_LOGW("MP-KML[%u] status feedback timeout", static_cast<unsigned>(deviceIndex_));
            if (firstFault)
            {
                DispatchEvent("alarm", "{\"code\":\"status_timeout\"}");
            }
            NotifyConnectionChanged();
        }

        return timedOut;
    }

    void KmlDevice::CheckResetTimeout()
    {
        bool timedOut = false;
        {
            std::lock_guard<std::mutex> lock(stateMutex_);
            const uint64_t now = SteadyNowMs();
            if (homing_ && resetDeadlineMs_ > 0 && now >= resetDeadlineMs_)
            {
                homing_ = false;
                resetState_ = "timeout";
                alarmActive_ = true;
                timedOut = true;
            }
        }

        if (timedOut)
        {
            IOUI_LOGW("MP-KML[%u] reset timeout", static_cast<unsigned>(deviceIndex_));
            DispatchEvent("reset.timeout", "{}");
            DispatchEvent("alarm", "{\"code\":\"reset_timeout\"}");
            PublishState(true);
        }
    }
}
