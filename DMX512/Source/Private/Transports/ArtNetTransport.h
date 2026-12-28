#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <cstdint>
#include <mutex>
#include <string>
#include <winsock2.h>
#include "../DmxTransport.h"

/// Art-Net 4 ArtDMX (OpCode 0x5000) over UDP，默认端口 6454。
class ArtNetTransport final : public IDmxTransport
{
public:
    ~ArtNetTransport() override;

    bool Open(const DmxConfig& config, std::string& error) override;
    void Close() override;
    bool SendFrame(const unsigned char* frame513, unsigned int size) override;
    const char* Name() const override { return "artnet"; }

private:
    SOCKET socket_ = INVALID_SOCKET;
    sockaddr_in target_ = {};
    DmxConfig config_;
    bool winsockStarted_ = false;
    std::uint8_t sequence_ = 0;
    std::mutex sendMutex_;

    bool ResolveTarget(std::string& error);
};
