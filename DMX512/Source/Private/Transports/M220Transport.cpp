#include "M220Transport.h"

#include <algorithm>
#include <cstring>
#include <chrono>
#include <sstream>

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

    constexpr int kMaxChannelsPerCommand = 15;
}

bool M220Transport::Open(const DmxConfig& config, std::string& error)
{
    Close();
    config_ = config;
    error.clear();
    {
        std::lock_guard<std::mutex> lock(sendMutex_);
        std::fill(std::begin(known_), std::end(known_), false);
        attemptedFrames_ = failedFrames_ = commands_ = completedCommands_ = bytesWritten_ = 0;
        lastSendMilliseconds_ = 0;
        if (writer_) { testOpen_ = true; return true; }
    }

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
        error = "open M-220 port failed: " + path + " (error " + std::to_string(GetLastError()) + ")";
        return false;
    }

    if (!Configure(error))
    {
        Close();
        return false;
    }

    // 强制首帧按差量发送全部 512 通道，确保模块上电/重连后被清零，
    // 不依赖模块是否保留上一次会话的输出。
    std::memset(lastFrame_, 0xFF, sizeof(lastFrame_));
    return true;
}

bool M220Transport::Configure(std::string& error)
{
    DCB dcb = {};
    dcb.DCBlength = sizeof(dcb);
    if (!GetCommState(handle_, &dcb))
    {
        error = "GetCommState failed (error " + std::to_string(GetLastError()) + ")";
        return false;
    }

    dcb.BaudRate = static_cast<DWORD>(config_.m220Baud > 0 ? config_.m220Baud : 9600);
    dcb.ByteSize = 8;
    dcb.StopBits = ONESTOPBIT;
    dcb.Parity = NOPARITY;
    dcb.fBinary = TRUE;
    dcb.fParity = FALSE;
    dcb.fDtrControl = DTR_CONTROL_DISABLE;
    dcb.fRtsControl = RTS_CONTROL_DISABLE;

    if (!SetCommState(handle_, &dcb))
    {
        error = "SetCommState failed (error " + std::to_string(GetLastError()) + ")";
        return false;
    }

    COMMTIMEOUTS timeouts = {};
    timeouts.ReadIntervalTimeout = 20;
    timeouts.ReadTotalTimeoutConstant = 20;
    timeouts.WriteTotalTimeoutMultiplier = 0;
    timeouts.WriteTotalTimeoutConstant = 500;
    SetCommTimeouts(handle_, &timeouts);
    return true;
}

void M220Transport::Close()
{
    std::lock_guard<std::mutex> lock(sendMutex_);
    testOpen_ = false;
    if (handle_ != INVALID_HANDLE_VALUE)
    {
        CloseHandle(handle_);
        handle_ = INVALID_HANDLE_VALUE;
    }
}

bool M220Transport::WriteAll(const unsigned char* data, unsigned int size)
{
    unsigned int offset = 0;
    while (offset < size)
    {
        DWORD written = 0;
        bool ok = true;
        if (writer_)
        {
            const int count = writer_(data + offset, size - offset);
            if (count <= 0 || static_cast<unsigned int>(count) > size - offset) return false;
            written = static_cast<DWORD>(count);
        }
        else ok = WriteFile(handle_, data + offset, size - offset, &written, nullptr) != FALSE;
        bytesWritten_ += written;
        if (!ok || written == 0)
            return false;
        offset += written;
    }
    return true;
}

bool M220Transport::SendRange(const unsigned char* slots, int start, int count)
{
    if (count <= 0 || count > kMaxChannelsPerCommand || start < 0 || start + count > 512)
        return false;

    unsigned char command[8 + kMaxChannelsPerCommand] = {};
    command[0] = 0xC8;
    command[1] = 0x00;
    command[2] = static_cast<unsigned char>(count);
    command[3] = 0xC7;
    command[4] = 0x00;
    command[5] = 0x00;
    command[6] = static_cast<unsigned char>((start >> 8) & 0xFF);
    command[7] = static_cast<unsigned char>(start & 0xFF);
    std::memcpy(command + 8, slots + start, static_cast<size_t>(count));

    ++commands_;
    if (!WriteAll(command, 8u + static_cast<unsigned int>(count)))
        return false;

    ++completedCommands_;
    std::memcpy(lastFrame_ + start, slots + start, static_cast<size_t>(count));
    std::fill(known_ + start, known_ + start + count, true);
    return true;
}

bool M220Transport::SendFrame(const unsigned char* frame513, unsigned int size)
{
    if (!frame513 || (size != 512 && size != 513))
        return false;

    std::lock_guard<std::mutex> lock(sendMutex_);
    if (handle_ == INVALID_HANDLE_VALUE && !testOpen_)
        return false;
    const auto started = std::chrono::steady_clock::now();
    ++attemptedFrames_;
    const auto finish = [&](bool ok) {
        if (!ok) { ++failedFrames_; std::fill(std::begin(known_), std::end(known_), false); }
        lastSendMilliseconds_ = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
        return ok;
    };

    const unsigned char* slots = frame513 + (size == 513 ? 1 : 0);
    int index = 0;
    while (index < 512)
    {
        if (known_[index] && slots[index] == lastFrame_[index])
        {
            ++index;
            continue;
        }

        const int start = index;
        int count = 0;
        while (index < 512 && count < kMaxChannelsPerCommand && (!known_[index] || slots[index] != lastFrame_[index]))
        {
            ++index;
            ++count;
        }

        if (!SendRange(slots, start, count))
            return finish(false);
    }
    return finish(true);
}

std::string M220Transport::StatisticsJson() const
{
    std::lock_guard<std::mutex> lock(sendMutex_);
    std::ostringstream json;
    json << "{\"feedback\":\"local_write_only\",\"physical_ack\":false,\"attempted_frames\":" << attemptedFrames_
         << ",\"failed_frames\":" << failedFrames_ << ",\"commands\":" << commands_
         << ",\"completed_commands\":" << completedCommands_ << ",\"bytes_written\":" << bytesWritten_
         << ",\"last_send_ms\":" << lastSendMilliseconds_ << "}";
    return json.str();
}
