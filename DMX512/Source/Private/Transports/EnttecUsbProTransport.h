#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <mutex>
#include <string>
#include "../DmxTransport.h"

/// Enttec DMX USB Pro 的“Output Only Send DMX Packet”协议。
/// 串口参数固定 57600 8N1，消息格式: 0x7E, label=6, len(LSB,MSB), payload, 0xE7。
class EnttecUsbProTransport final : public IDmxTransport
{
public:
    bool Open(const DmxConfig& config, std::string& error) override;
    void Close() override;
    bool SendFrame(const unsigned char* frame513, unsigned int size) override;
    const char* Name() const override { return "enttec_usb_pro"; }
    bool ContinuousRefresh() const override { return false; }

private:
    HANDLE handle_ = INVALID_HANDLE_VALUE;
    DmxConfig config_;
    std::mutex sendMutex_;

    bool Configure(std::string& error);
    bool WriteAll(const unsigned char* data, unsigned int size);
};
