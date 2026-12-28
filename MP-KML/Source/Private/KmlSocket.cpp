#include "KmlSocket.h"

#include <algorithm>
#include <chrono>
#include <cstring>

#if IOUI_PLATFORM_WINDOWS
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#pragma comment(lib, "ws2_32.lib")
#else
#include <arpa/inet.h>
#include <cerrno>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace
{
#if IOUI_PLATFORM_WINDOWS
    using NativeSocket = SOCKET;
    const NativeSocket kInvalidSocket = INVALID_SOCKET;

    int LastSocketError()
    {
        return WSAGetLastError();
    }

    bool IsWouldBlock(int errorCode)
    {
        return errorCode == WSAEWOULDBLOCK;
    }

    bool IsConnectInProgress(int errorCode)
    {
        return errorCode == WSAEWOULDBLOCK || errorCode == WSAEINPROGRESS;
    }

    bool IsInterrupted(int errorCode)
    {
        return errorCode == WSAEINTR;
    }

    void CloseNative(NativeSocket socketHandle)
    {
        if (socketHandle != kInvalidSocket)
        {
            closesocket(socketHandle);
        }
    }

    void ShutdownNative(NativeSocket socketHandle)
    {
        if (socketHandle != kInvalidSocket)
        {
            ::shutdown(socketHandle, SD_BOTH);
        }
    }

    bool SetNonBlocking(NativeSocket socketHandle)
    {
        u_long mode = 1;
        return ioctlsocket(socketHandle, FIONBIO, &mode) == 0;
    }

    bool WaitWritable(NativeSocket socketHandle, int timeoutMs)
    {
        fd_set writeSet;
        fd_set errorSet;
        FD_ZERO(&writeSet);
        FD_ZERO(&errorSet);
        FD_SET(socketHandle, &writeSet);
        FD_SET(socketHandle, &errorSet);

        timeval timeout{};
        timeout.tv_sec = timeoutMs / 1000;
        timeout.tv_usec = (timeoutMs % 1000) * 1000;

        const int result = select(0, nullptr, &writeSet, &errorSet, &timeout);
        return result > 0 && (FD_ISSET(socketHandle, &writeSet) || FD_ISSET(socketHandle, &errorSet));
    }

    bool WaitReadable(NativeSocket socketHandle, int timeoutMs)
    {
        fd_set readSet;
        FD_ZERO(&readSet);
        FD_SET(socketHandle, &readSet);

        timeval timeout{};
        timeout.tv_sec = timeoutMs / 1000;
        timeout.tv_usec = (timeoutMs % 1000) * 1000;

        return select(0, &readSet, nullptr, nullptr, &timeout) > 0 && FD_ISSET(socketHandle, &readSet);
    }
#else
    using NativeSocket = int;
    const NativeSocket kInvalidSocket = -1;

    int LastSocketError()
    {
        return errno;
    }

    bool IsWouldBlock(int errorCode)
    {
        return errorCode == EAGAIN || errorCode == EWOULDBLOCK;
    }

    bool IsConnectInProgress(int errorCode)
    {
        return errorCode == EINPROGRESS || errorCode == EALREADY;
    }

    bool IsInterrupted(int errorCode)
    {
        return errorCode == EINTR;
    }

    void CloseNative(NativeSocket socketHandle)
    {
        if (socketHandle != kInvalidSocket)
        {
            ::close(socketHandle);
        }
    }

    void ShutdownNative(NativeSocket socketHandle)
    {
        if (socketHandle != kInvalidSocket)
        {
            ::shutdown(socketHandle, SHUT_RDWR);
        }
    }

    bool SetNonBlocking(NativeSocket socketHandle)
    {
        const int flags = fcntl(socketHandle, F_GETFL, 0);
        if (flags < 0)
        {
            return false;
        }
        return fcntl(socketHandle, F_SETFL, flags | O_NONBLOCK) == 0;
    }

    bool WaitWritable(NativeSocket socketHandle, int timeoutMs)
    {
        fd_set writeSet;
        fd_set errorSet;
        FD_ZERO(&writeSet);
        FD_ZERO(&errorSet);
        FD_SET(socketHandle, &writeSet);
        FD_SET(socketHandle, &errorSet);

        timeval timeout{};
        timeout.tv_sec = timeoutMs / 1000;
        timeout.tv_usec = (timeoutMs % 1000) * 1000;

        const int result = select(socketHandle + 1, nullptr, &writeSet, &errorSet, &timeout);
        return result > 0 && (FD_ISSET(socketHandle, &writeSet) || FD_ISSET(socketHandle, &errorSet));
    }

    bool WaitReadable(NativeSocket socketHandle, int timeoutMs)
    {
        fd_set readSet;
        FD_ZERO(&readSet);
        FD_SET(socketHandle, &readSet);

        timeval timeout{};
        timeout.tv_sec = timeoutMs / 1000;
        timeout.tv_usec = (timeoutMs % 1000) * 1000;

        return select(socketHandle + 1, &readSet, nullptr, nullptr, &timeout) > 0 && FD_ISSET(socketHandle, &readSet);
    }
#endif

    bool SetNoDelay(NativeSocket socketHandle)
    {
        int enabled = 1;
        return setsockopt(
            socketHandle,
            IPPROTO_TCP,
            TCP_NODELAY,
            reinterpret_cast<const char*>(&enabled),
            static_cast<int>(sizeof(enabled))) == 0;
    }

    bool FillAddress(sockaddr_in* address, const std::string& ip, uint16_t port)
    {
        if (!address)
        {
            return false;
        }

        std::memset(address, 0, sizeof(*address));
        address->sin_family = AF_INET;
        address->sin_port = htons(port);
        return inet_pton(AF_INET, ip.c_str(), &address->sin_addr) == 1;
    }
}

namespace kml
{
    bool SocketRuntime::Ensure()
    {
#if IOUI_PLATFORM_WINDOWS
        static const bool initialized = []() {
            WSADATA data{};
            return WSAStartup(MAKEWORD(2, 2), &data) == 0;
        }();
        return initialized;
#else
        return true;
#endif
    }

    TcpClient::TcpClient()
        : handle_(-1)
    {
    }

    TcpClient::~TcpClient()
    {
        Close();
    }

    void TcpClient::Adopt(intptr_t handle)
    {
        Close();
        handle_.store(handle, std::memory_order_release);
    }

    bool TcpClient::IsOpen() const
    {
        return handle_.load(std::memory_order_acquire) >= 0;
    }

    bool TcpClient::Connect(const std::string& ip, uint16_t port, int timeoutMs)
    {
        if (!SocketRuntime::Ensure())
        {
            return false;
        }

        Close();

        const NativeSocket socketHandle = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (socketHandle == kInvalidSocket)
        {
            return false;
        }

        if (!SetNonBlocking(socketHandle))
        {
            CloseNative(socketHandle);
            return false;
        }

        sockaddr_in address{};
        if (!FillAddress(&address, ip, port))
        {
            CloseNative(socketHandle);
            return false;
        }

        const int clampedTimeout = std::max(1, timeoutMs);
        const int connectResult = ::connect(
            socketHandle,
            reinterpret_cast<const sockaddr*>(&address),
            static_cast<int>(sizeof(address)));

        if (connectResult != 0)
        {
            const int errorCode = LastSocketError();
            if (!IsConnectInProgress(errorCode))
            {
                CloseNative(socketHandle);
                return false;
            }

            if (!WaitWritable(socketHandle, clampedTimeout))
            {
                CloseNative(socketHandle);
                return false;
            }

            int socketError = 0;
#if IOUI_PLATFORM_WINDOWS
            int socketErrorLength = static_cast<int>(sizeof(socketError));
#else
            socklen_t socketErrorLength = static_cast<socklen_t>(sizeof(socketError));
#endif
            if (getsockopt(
                    socketHandle,
                    SOL_SOCKET,
                    SO_ERROR,
                    reinterpret_cast<char*>(&socketError),
                    &socketErrorLength) != 0
                || socketError != 0)
            {
                CloseNative(socketHandle);
                return false;
            }
        }

        SetNoDelay(socketHandle);
        handle_.store(static_cast<intptr_t>(socketHandle), std::memory_order_release);
        return true;
    }

    void TcpClient::Shutdown()
    {
        const intptr_t rawHandle = handle_.load(std::memory_order_acquire);
        if (rawHandle >= 0)
        {
            ShutdownNative(static_cast<NativeSocket>(rawHandle));
        }
    }

    void TcpClient::Close()
    {
        const intptr_t rawHandle = handle_.exchange(-1, std::memory_order_acq_rel);
        if (rawHandle >= 0)
        {
            CloseNative(static_cast<NativeSocket>(rawHandle));
        }
    }

    int TcpClient::SendAll(const std::string& payload)
    {
        if (payload.empty())
        {
            return 0;
        }

        const intptr_t rawHandle = handle_.load(std::memory_order_acquire);
        if (rawHandle < 0)
        {
            return -1;
        }
        const NativeSocket socketHandle = static_cast<NativeSocket>(rawHandle);

        size_t sent = 0;
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(2000);

        while (sent < payload.size())
        {
            const int remaining = static_cast<int>(payload.size() - sent);
            const int result = ::send(
                socketHandle,
                payload.data() + sent,
                remaining,
                0);

            if (result > 0)
            {
                sent += static_cast<size_t>(result);
                continue;
            }

            if (result == 0)
            {
                return -1;
            }

            const int errorCode = LastSocketError();
            if (IsInterrupted(errorCode))
            {
                continue;
            }
            if (IsWouldBlock(errorCode))
            {
                if (std::chrono::steady_clock::now() >= deadline)
                {
                    return -1;
                }
                WaitWritable(socketHandle, 100);
                continue;
            }
            return -1;
        }

        return static_cast<int>(sent);
    }

    int TcpClient::Receive(char* buffer, int capacity)
    {
        if (!buffer || capacity <= 0)
        {
            return -1;
        }

        const intptr_t rawHandle = handle_.load(std::memory_order_acquire);
        if (rawHandle < 0)
        {
            return -1;
        }
        const NativeSocket socketHandle = static_cast<NativeSocket>(rawHandle);

        const int result = ::recv(socketHandle, buffer, capacity, 0);
        if (result > 0)
        {
            return result;
        }
        if (result == 0)
        {
            // 对端优雅关闭。
            return -1;
        }

        const int errorCode = LastSocketError();
        if (IsWouldBlock(errorCode) || IsInterrupted(errorCode))
        {
            return 0;
        }
        return -1;
    }

    TcpListener::TcpListener()
        : handle_(-1)
    {
    }

    TcpListener::~TcpListener()
    {
        Close();
    }

    bool TcpListener::IsOpen() const
    {
        return handle_.load(std::memory_order_acquire) >= 0;
    }

    bool TcpListener::Listen(const std::string& bindIp, uint16_t port)
    {
        if (!SocketRuntime::Ensure())
        {
            return false;
        }

        Close();

        const NativeSocket socketHandle = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (socketHandle == kInvalidSocket)
        {
            return false;
        }

        if (!SetNonBlocking(socketHandle))
        {
            CloseNative(socketHandle);
            return false;
        }

        // 刻意不使用 SO_REUSEADDR: Windows 下它允许其他进程抢占同一端口,
        // 多实例时还会静默共享 (MP-YDL 已踩过这个坑)。
        sockaddr_in address{};
        if (!FillAddress(&address, bindIp, port))
        {
            CloseNative(socketHandle);
            return false;
        }

        if (::bind(socketHandle, reinterpret_cast<const sockaddr*>(&address), static_cast<int>(sizeof(address))) != 0)
        {
            CloseNative(socketHandle);
            return false;
        }

        if (::listen(socketHandle, 8) != 0)
        {
            CloseNative(socketHandle);
            return false;
        }

        handle_.store(static_cast<intptr_t>(socketHandle), std::memory_order_release);
        return true;
    }

    std::unique_ptr<TcpClient> TcpListener::Accept(int timeoutMs)
    {
        const intptr_t rawHandle = handle_.load(std::memory_order_acquire);
        if (rawHandle < 0)
        {
            return nullptr;
        }
        const NativeSocket socketHandle = static_cast<NativeSocket>(rawHandle);

        if (!WaitReadable(socketHandle, std::max(1, timeoutMs)))
        {
            return nullptr;
        }

        sockaddr_in remote{};
#if IOUI_PLATFORM_WINDOWS
        int remoteLength = static_cast<int>(sizeof(remote));
#else
        socklen_t remoteLength = static_cast<socklen_t>(sizeof(remote));
#endif
        const NativeSocket accepted = ::accept(
            socketHandle,
            reinterpret_cast<sockaddr*>(&remote),
            &remoteLength);
        if (accepted == kInvalidSocket)
        {
            return nullptr;
        }

        if (!SetNonBlocking(accepted))
        {
            CloseNative(accepted);
            return nullptr;
        }
        SetNoDelay(accepted);

        std::unique_ptr<TcpClient> client(new TcpClient());
        client->Adopt(static_cast<intptr_t>(accepted));
        return client;
    }

    void TcpListener::Close()
    {
        const intptr_t rawHandle = handle_.exchange(-1, std::memory_order_acq_rel);
        if (rawHandle >= 0)
        {
            CloseNative(static_cast<NativeSocket>(rawHandle));
        }
    }
}
