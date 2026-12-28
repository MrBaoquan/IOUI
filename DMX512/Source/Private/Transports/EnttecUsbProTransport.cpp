#include "EnttecUsbProTransport.h"

#include <algorithm>
#include <cstring>

namespace
{
    std::string EnsureDevicePath(const std::string& port)
    {
        if (port.rfind("\\\\.\\", 0) == 0)
            return port;
        if (port.size() >= 4 && (port.rfind("COM", 0) == 0 || port.rfind("com", 0) == 0))
            return "\\\\.\\" + port;
        return port;
    }
}

bool EnttecUsbProTransport::Open(const DmxConfig& config, std::string& error)
{
    Close();
    config_ = config;
    error.clear();

    const std::string path = EnsureDevicePath(config.port);
    handle_ = CreateFileA(
        path.c_str(),
        GENERIC_READ | GENERIC_WRITE,
        0,
        nullptr,
        OPEN_EXISTING,
        0,
        nullptr);
    if (handle_ == INVALID_HANDLE_VALUE)
    {
        error = "open Enttec port failed: " + path + " (error " + std::to_string(GetLastError()) + ")";
        return false;
    }
    if (!Configure(error))
    {
        Close();
        return false;
    }
    return true;
}

bool EnttecUsbProTransport::Configure(std::string& error)
{
    DCB dcb = {};
    dcb.DCBlength = sizeof(dcb);
    if (!GetCommState(handle_, &dcb))
    {
        error = "GetCommState failed (error " + std::to_string(GetLastError()) + ")";
        return false;
    }

    dcb.BaudRate = static_cast<DWORD>(config_.enttecBaud > 0 ? config_.enttecBaud : 57600);
    dcb.ByteSize = 8;
    dcb.StopBits = ONESTOPBIT;
    dcb.Parity = NOPARITY;
    dcb.fBinary = TRUE;
    dcb.fParity = FALSE;
    dcb.fDtrControl = DTR_CONTROL_ENABLE;
    dcb.fRtsControl = RTS_CONTROL_ENABLE;

    if (!SetCommState(handle_, &dcb))
    {
        error = "SetCommState failed (error " + std::to_string(GetLastError()) + ")";
        return false;
    }

    COMMTIMEOUTS timeouts = {};
    timeouts.ReadIntervalTimeout = 20;
    timeouts.ReadTotalTimeoutConstant = 20;
    timeouts.WriteTotalTimeoutMultiplier = 0;
    timeouts.WriteTotalTimeoutConstant = 200;
    SetCommTimeouts(handle_, &timeouts);
    return true;
}

void EnttecUsbProTransport::Close()
{
    std::lock_guard<std::mutex> lock(sendMutex_);
    if (handle_ != INVALID_HANDLE_VALUE)
    {
        CloseHandle(handle_);
        handle_ = INVALID_HANDLE_VALUE;
    }
}

bool EnttecUsbProTransport::WriteAll(const unsigned char* data, unsigned int size)
{
    unsigned int offset = 0;
    while (offset < size)
    {
        DWORD written = 0;
        if (!WriteFile(handle_, data + offset, size - offset, &written, nullptr) || written == 0)
            return false;
        offset += written;
    }
    return true;
}

bool EnttecUsbProTransport::SendFrame(const unsigned char* frame513, unsigned int size)
{
    if (!frame513 || (size != 512 && size != 513))
        return false;

    std::lock_guard<std::mutex> lock(sendMutex_);
    if (handle_ == INVALID_HANDLE_VALUE)
        return false;

    // payload = start code (0) + 512 slots
    unsigned char packet[4 + 513 + 1];
    packet[0] = 0x7E;
    packet[1] = 0x06;
    packet[2] = 0x01; // 513 & 0xFF
    packet[3] = 0x02; // 513 >> 8

    packet[4] = 0;
    if (size == 513)
        std::memcpy(packet + 5, frame513 + 1, 512);
    else
        std::memcpy(packet + 5, frame513, 512);

    packet[4 + 513] = 0xE7;
    return WriteAll(packet, sizeof(packet));
}
