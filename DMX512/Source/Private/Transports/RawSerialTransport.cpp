#include "RawSerialTransport.h"

#include <algorithm>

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

bool RawSerialTransport::Open(const DmxConfig& config, std::string& error)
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
        error = "open serial failed: " + path + " (error " + std::to_string(GetLastError()) + ")";
        return false;
    }

    if (!Configure(error))
    {
        Close();
        return false;
    }
    return true;
}

bool RawSerialTransport::Configure(std::string& error)
{
    DCB dcb = {};
    dcb.DCBlength = sizeof(dcb);
    if (!GetCommState(handle_, &dcb))
    {
        error = "GetCommState failed (error " + std::to_string(GetLastError()) + ")";
        return false;
    }

    dcb.BaudRate = static_cast<DWORD>(config_.baud > 0 ? config_.baud : 250000);
    dcb.ByteSize = static_cast<BYTE>(std::max(5, std::min(8, config_.dataBits)));
    dcb.StopBits = config_.stopBits >= 2 ? TWOSTOPBITS : ONESTOPBIT;
    if (config_.parity == "even")
        dcb.Parity = EVENPARITY;
    else if (config_.parity == "odd")
        dcb.Parity = ODDPARITY;
    else
        dcb.Parity = NOPARITY;
    dcb.fBinary = TRUE;
    dcb.fParity = dcb.Parity != NOPARITY;
    dcb.fDtrControl = DTR_CONTROL_ENABLE;
    dcb.fRtsControl = RTS_CONTROL_ENABLE;

    if (!SetCommState(handle_, &dcb))
    {
        error = "SetCommState failed (error " + std::to_string(GetLastError()) + ")";
        return false;
    }

    COMMTIMEOUTS timeouts = {};
    timeouts.ReadIntervalTimeout = 20;
    timeouts.ReadTotalTimeoutMultiplier = 0;
    timeouts.ReadTotalTimeoutConstant = 20;
    timeouts.WriteTotalTimeoutMultiplier = 0;
    timeouts.WriteTotalTimeoutConstant = 100;
    SetCommTimeouts(handle_, &timeouts);
    return true;
}

void RawSerialTransport::Close()
{
    std::lock_guard<std::mutex> lock(sendMutex_);
    if (handle_ != INVALID_HANDLE_VALUE)
    {
        CloseHandle(handle_);
        handle_ = INVALID_HANDLE_VALUE;
    }
}

bool RawSerialTransport::WriteAll(const unsigned char* data, unsigned int size)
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

bool RawSerialTransport::SendFrame(const unsigned char* frame513, unsigned int size)
{
    if (!frame513 || (size != 512 && size != 513))
        return false;

    std::lock_guard<std::mutex> lock(sendMutex_);
    if (handle_ == INVALID_HANDLE_VALUE)
        return false;

    // DMX512 物理层: BREAK (>=88us) + MAB (>=8us) + start code + 512 slots。
    // Windows 串口驱动的 BREAK 长度受驱动实现影响，break_us 只能作为下限提示。
    if (!EscapeCommFunction(handle_, SETBREAK))
        return false;
    if (config_.breakUs > 0)
        Sleep(static_cast<DWORD>(std::max(1, config_.breakUs / 1000)));
    if (!EscapeCommFunction(handle_, CLRBREAK))
        return false;
    if (config_.mabUs > 0)
        Sleep(static_cast<DWORD>(std::max(1, config_.mabUs / 1000)));

    if (size == 513)
        return WriteAll(frame513, 513);

    unsigned char buffer[513] = {0};
    std::copy(frame513, frame513 + 512, buffer + 1);
    return WriteAll(buffer, 513);
}
