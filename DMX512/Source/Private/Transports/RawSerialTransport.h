#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <mutex>
#include <string>
#include "../DmxTransport.h"

class RawSerialTransport final : public IDmxTransport
{
public:
    bool Open(const DmxConfig& config, std::string& error) override;
    void Close() override;
    bool SendFrame(const unsigned char* frame513, unsigned int size) override;
    const char* Name() const override { return "raw_serial"; }

private:
    HANDLE handle_ = INVALID_HANDLE_VALUE;
    DmxConfig config_;
    std::mutex sendMutex_;

    bool Configure(std::string& error);
    bool WriteAll(const unsigned char* data, unsigned int size);
};
