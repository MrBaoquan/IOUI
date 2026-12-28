#pragma once

#include <windows.h>
#include <mutex>
#include <string>
#include <functional>
#include <cstdint>
#include "../DmxTransport.h"

/// M-220 RS485→DMX512 模块（r2d 模式）。
/// 协议: C8 00 Len C7 00 00 AddrHi AddrLo d0..dn，Len 1..15，地址 0-based。
/// 模块保持输出值，因此只在帧变化时发送差量。
class M220Transport final : public IDmxTransport
{
public:
    M220Transport() = default;
    /// Explicit byte-writer seam for isolated protocol tests; never opens a serial port.
    explicit M220Transport(std::function<int(const unsigned char*, unsigned int)> writer) : writer_(std::move(writer)) {}
    bool Open(const DmxConfig& config, std::string& error) override;
    void Close() override;
    bool SendFrame(const unsigned char* frame513, unsigned int size) override;
    const char* Name() const override { return "m220_rs485"; }
    bool ContinuousRefresh() const override { return false; }
    std::string StatisticsJson() const override;

private:
    HANDLE handle_ = INVALID_HANDLE_VALUE;
    DmxConfig config_;
    mutable std::mutex sendMutex_;
    unsigned char lastFrame_[512] = {0};
    bool known_[512] = {false};
    bool testOpen_ = false;
    std::function<int(const unsigned char*, unsigned int)> writer_;
    std::uint64_t attemptedFrames_ = 0, failedFrames_ = 0, commands_ = 0, completedCommands_ = 0, bytesWritten_ = 0;
    double lastSendMilliseconds_ = 0;

    bool Configure(std::string& error);
    bool WriteAll(const unsigned char* data, unsigned int size);
    bool SendRange(const unsigned char* slots, int start, int count);
};
