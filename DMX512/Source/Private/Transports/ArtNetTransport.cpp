#include "ArtNetTransport.h"

#include <algorithm>
#include <cstring>
#include <ws2tcpip.h>

#pragma comment(lib, "ws2_32.lib")

namespace
{
    void WriteBigEndian16(unsigned char* out, unsigned int value)
    {
        out[0] = static_cast<unsigned char>((value >> 8) & 0xFF);
        out[1] = static_cast<unsigned char>(value & 0xFF);
    }
}

ArtNetTransport::~ArtNetTransport()
{
    Close();
}

bool ArtNetTransport::ResolveTarget(std::string& error)
{
    target_ = {};
    target_.sin_family = AF_INET;
    target_.sin_port = htons(static_cast<u_short>(config_.artnetPort > 0 ? config_.artnetPort : 6454));

    const std::string& host = config_.artnetTarget;
    if (host.empty())
    {
        error = "artnet target_ip is empty";
        return false;
    }

    if (InetPtonA(AF_INET, host.c_str(), &target_.sin_addr) != 1)
    {
        addrinfo hints = {};
        hints.ai_family = AF_INET;
        hints.ai_socktype = SOCK_DGRAM;
        addrinfo* result = nullptr;
        if (getaddrinfo(host.c_str(), nullptr, &hints, &result) != 0 || !result)
        {
            error = "artnet target_ip cannot be resolved: " + host;
            return false;
        }
        target_.sin_addr = reinterpret_cast<sockaddr_in*>(result->ai_addr)->sin_addr;
        freeaddrinfo(result);
    }
    return true;
}

bool ArtNetTransport::Open(const DmxConfig& config, std::string& error)
{
    Close();
    config_ = config;
    error.clear();

    WSADATA wsaData = {};
    if (WSAStartup(MAKEWORD(2, 2), &wsaData) != 0)
    {
        error = "WSAStartup failed";
        return false;
    }
    winsockStarted_ = true;

    if (!ResolveTarget(error))
    {
        Close();
        return false;
    }

    socket_ = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (socket_ == INVALID_SOCKET)
    {
        error = "artnet socket creation failed (error " + std::to_string(WSAGetLastError()) + ")";
        Close();
        return false;
    }

    // 广播目标（x.x.x.255）需要 SO_BROADCAST；普通单播无副作用。
    BOOL broadcast = TRUE;
    setsockopt(socket_, SOL_SOCKET, SO_BROADCAST, reinterpret_cast<const char*>(&broadcast), sizeof(broadcast));
    return true;
}

void ArtNetTransport::Close()
{
    std::lock_guard<std::mutex> lock(sendMutex_);
    if (socket_ != INVALID_SOCKET)
    {
        closesocket(socket_);
        socket_ = INVALID_SOCKET;
    }
    if (winsockStarted_)
    {
        WSACleanup();
        winsockStarted_ = false;
    }
}

bool ArtNetTransport::SendFrame(const unsigned char* frame513, unsigned int size)
{
    if (!frame513 || (size != 512 && size != 513))
        return false;

    std::lock_guard<std::mutex> lock(sendMutex_);
    if (socket_ == INVALID_SOCKET)
        return false;

    // ArtDMX: ID[8] OpCode[2] ProtVerHi ProtVerLo Sequence Physical SubUni Net Length[2] Data[512]
    unsigned char packet[18 + 512] = {};
    std::memcpy(packet, "Art-Net\0", 8);
    packet[8] = 0x00; // OpCode 0x5000, little-endian
    packet[9] = 0x50;
    packet[10] = 0;   // protocol version 14
    packet[11] = 14;
    // Art-Net: 0 = sequence disabled; prefer 1..255.
    if (++sequence_ == 0)
        sequence_ = 1;
    packet[12] = sequence_;
    packet[13] = 0;   // physical input port
    packet[14] = static_cast<unsigned char>(config_.universe & 0xFF);        // SubUni
    packet[15] = static_cast<unsigned char>((config_.universe >> 8) & 0x7F); // Net
    WriteBigEndian16(packet + 16, 512);

    if (size == 513)
        std::memcpy(packet + 18, frame513 + 1, 512);
    else
        std::memcpy(packet + 18, frame513, 512);

    const int sent = sendto(
        socket_,
        reinterpret_cast<const char*>(packet),
        sizeof(packet),
        0,
        reinterpret_cast<const sockaddr*>(&target_),
        sizeof(target_));

    return sent == static_cast<int>(sizeof(packet));
}
