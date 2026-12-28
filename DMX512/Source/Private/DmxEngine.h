#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "DmxConfig.h"
#include "DmxTransport.h"

class DmxEngine
{
public:
    DmxEngine();
    ~DmxEngine();

    bool Open(const DmxConfig& config, std::string& error);
    bool Open(const DmxConfig& config, std::string& error, std::unique_ptr<IDmxTransport> transport);
    void Close();
    bool BeginManaged();
    bool EndManaged();
    bool EnableManaged(bool enabled);
    bool SendManagedAndDrain(const unsigned char* frame, unsigned int size, bool close);
    bool ResumeLegacy();

    bool SubmitFrame(const unsigned char* data, unsigned int size);
    bool SubmitTest(const std::string& json);
    bool Blackout();
    bool SetDof(const float* values, int count);
    bool GetDof(float* values, int count) const;
    bool GetDofShort(short* values, int count) const;
    bool GetLastFrame(unsigned char* out, int capacity, int& size) const;

    std::string StatusJson() const;
    std::string CapabilitiesJson() const;
    const DmxConfig& Config() const { return config_; }
    bool IsOnline() const { return online_.load(); }

private:
    void SenderLoop();
    void ApplyDofLocked(const float* values, int count);
    void ApplyPatternLocked(const std::string& pattern);
    void ApplyCellLocked(int row, int col, int value);
    void ClearLocked();
    unsigned char ToByte(float value) const;
    std::unique_ptr<IDmxTransport> CreateTransport(std::string& error) const;

    DmxConfig config_;
    mutable std::mutex mutex_;
    std::mutex sendFence_;
    bool managed_ = false;
    bool enabled_ = true;
    bool frameReady_ = false;
    bool sentSinceOpen_ = false;
    std::condition_variable cv_;
    std::thread worker_;
    std::unique_ptr<IDmxTransport> transport_;
    std::atomic<bool> running_{false};
    std::atomic<bool> online_{false};
    bool dirty_ = true;
    unsigned char frame_[513] = {0};
    unsigned char lastSent_[513] = {0};
    std::vector<float> dof_;
    std::uint64_t framesSent_ = 0;
    std::uint32_t lastFps_ = 0;
    std::string lastError_;
    std::chrono::steady_clock::time_point fpsWindowStart_;
    std::uint64_t fpsWindowFrames_ = 0;
};
