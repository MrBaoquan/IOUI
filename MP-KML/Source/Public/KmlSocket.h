/**
 * 仅服务于 MP-KML 的轻量 TCP 封装。
 *
 * 为什么不用 vendor/includes/TISocket.hpp:
 *   - 它的 Windows TCP 分支没有接收循环, 也无法处理半包/多帧;
 *   - 消息队列无上限, 长期运行会堆积;
 *   - 没有连接超时、重连和 TCP_NODELAY。
 * 本封装只提供 10Hz 小报文需要的三件事: 带超时的连接、完整发送、非阻塞接收。
 *
 * 句柄用 intptr_t 保存, 避免在本头里引入 winsock2/windows.h 的顺序问题。
 */
#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>

#include "IOUIPlatform.h"

namespace kml
{
    class SocketRuntime
    {
    public:
        static bool Ensure();
    };

    class TcpClient
    {
    public:
        TcpClient();
        ~TcpClient();

        TcpClient(const TcpClient&) = delete;
        TcpClient& operator=(const TcpClient&) = delete;

        bool Connect(const std::string& ip, uint16_t port, int timeoutMs);
        bool IsOpen() const;

        /** 接管一个已建立连接的 socket (由 TcpListener::Accept 使用)。 */
        void Adopt(intptr_t handle);

        /** 唤醒阻塞中的 send/recv, 但不关闭句柄; 可在其他线程调用。 */
        void Shutdown();
        void Close();

        /** 发送完整 payload; 返回实际发送字节数, 失败返回 -1。 */
        int SendAll(const std::string& payload);

        /** 非阻塞接收; >0 字节数, 0 暂时无数据, -1 对端关闭或错误。 */
        int Receive(char* buffer, int capacity);

    private:
        std::atomic<intptr_t> handle_;
    };

    class TcpListener
    {
    public:
        TcpListener();
        ~TcpListener();

        TcpListener(const TcpListener&) = delete;
        TcpListener& operator=(const TcpListener&) = delete;

        bool Listen(const std::string& bindIp, uint16_t port);
        bool IsOpen() const;

        /** 等待并接受一个连接; 超时返回 nullptr。 */
        std::unique_ptr<TcpClient> Accept(int timeoutMs);

        void Close();

    private:
        std::atomic<intptr_t> handle_;
    };
}
