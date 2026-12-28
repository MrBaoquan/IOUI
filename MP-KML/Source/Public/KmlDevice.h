/**
 * MP-KML 单实例设备。
 *
 * 一个实例两条 TCP 链路:
 *   - 命令: 主动连接 平台:9601, 10Hz 发送 A0/A1
 *   - 状态: 默认监听 9600, 接收 B0; 也支持 client 模式反向连接
 *
 * 宿主线程只写目标快照, 所有网络 I/O 都在本类的线程里完成,
 * 保证 SetDeviceDO 不会阻塞宿主帧。
 */
#pragma once

#include <array>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

#include "KmlConfig.h"
#include "KmlProtocol.h"
#include "KmlSocket.h"

namespace kml
{
    class KmlDevice
    {
    public:
        using EventSink = std::function<void(const std::string& eventName, const std::string& payloadJson)>;
        using RawSink = std::function<void(const std::string& rawLine)>;

        KmlDevice(uint8_t deviceIndex, const KmlConfig& config);
        ~KmlDevice();

        KmlDevice(const KmlDevice&) = delete;
        KmlDevice& operator=(const KmlDevice&) = delete;

        bool Start();
        void Stop();

        void ApplyDOF(const float* values, int count);
        void ApplyDO(const short* values, int count);

        void GetDOShort(short* out) const;
        void GetDOFloat(float* out) const;
        void GetDI(uint8_t* out) const;
        void GetAD(short* out) const;

        bool RequestReset(const char* source);
        bool SendPositionOnce(const double heightsMm[3], std::string* error);
        bool SendRawFrame(const std::string& frame, std::string* error);

        std::string BuildStateJson() const;

        const KmlConfig& Config() const { return config_; }
        uint8_t DeviceIndex() const { return deviceIndex_; }

        void SetEventSink(EventSink sink);
        void SetRawInSink(RawSink sink);

    private:
        void SenderLoop();
        void StatusLoop();
        bool EnsureCommandConnected();
        void ProcessIncoming(const char* data, size_t size);
        void HandleLine(const std::string& line);
        void HandleFeedback(const CylinderFeedback& feedback);
        bool CheckStatusTimeout();
        void CheckResetTimeout();

        void PublishState(bool force);
        std::string CurrentStateLocked() const;
        std::string BuildStateJsonLocked() const;
        double HomeMeanLocked() const;
        bool StatusAliveLocked(uint64_t nowMs) const;

        void DispatchEvent(const std::string& eventName, const std::string& payloadJson);
        void DispatchRawIn(const std::string& line);
        void NotifyConnectionChanged();

        void LogClampLocked(const char* axis, double requested, double applied);

    private:
        uint8_t deviceIndex_ = 0;
        KmlConfig config_;

        mutable std::mutex stateMutex_;
        std::mutex sendMutex_;
        std::mutex sinkMutex_;
        std::mutex wakeMutex_;
        std::condition_variable wake_;

        std::atomic<bool> running_{ false };
        std::atomic<bool> stop_{ false };
        std::thread senderThread_;
        std::thread statusThread_;

        std::unique_ptr<TcpClient> commandSocket_;
        std::unique_ptr<TcpClient> statusSocket_;
        std::unique_ptr<TcpListener> listener_;

        EventSink eventSink_;
        RawSink rawInSink_;

        std::array<float, 16> doFloat_{};
        std::array<short, 16> doShort_{};

        double targetPitchDeg_ = 0.0;
        double targetRollDeg_ = 0.0;
        double targetZMm_ = 0.0;

        bool resetHeld_ = false;
        bool homing_ = false;
        bool resetFrameSent_ = false;
        bool pendingOpenReset_ = false;
        uint64_t resetDeadlineMs_ = 0;
        std::string resetState_ = "idle";

        double directHoldH_[3] = { 50.0, 50.0, 50.0 };
        uint64_t directHoldUntilMs_ = 0;

        double actualH_[3] = { 0.0, 0.0, 0.0 };
        double prevH_[3] = { 0.0, 0.0, 0.0 };
        bool hasFeedback_ = false;
        uint64_t lastFeedbackMs_ = 0;
        uint64_t statusLinkSinceMs_ = 0;
        uint64_t lastSendMs_ = 0;

        bool homed_ = false;
        bool inMotion_ = false;
        bool atTarget_ = false;
        uint64_t motionHoldUntilMs_ = 0;

        bool commandConnected_ = false;
        bool statusConnected_ = false;
        bool commandFault_ = false;
        bool statusFault_ = false;
        bool parseFault_ = false;
        bool alarmActive_ = false;
        int consecutiveParseErrors_ = 0;

        uint64_t nextCommandReconnectMs_ = 0;
        uint64_t nextStatusReconnectMs_ = 0;
        uint64_t lastClampLogMs_ = 0;
        uint64_t lastConnectFailureLogMs_ = 0;
        uint64_t lastStatePublishMs_ = 0;
        std::string lastPublishedState_;

        std::string rxBuffer_;
    };
}
