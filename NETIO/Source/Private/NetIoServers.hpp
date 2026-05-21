// NetIoServers.hpp
// 基于 Boost.Beast (WebSocket) 与 Boost.Asio (TCP) 的服务器实现.
// Header-only; 由 IOUI.cpp 直接包含. 所有 IO 共享一个 io_context 与线程.
//
// 设计要点:
//   - WebSocket: Boost.Beast websocket::stream, 文本帧, 多客户端广播/单发.
//   - TCP:       Boost.Asio 原生, NDJSON 换行分隔帧 (\n 结尾),
//                简单通用, 任意语言客户端都能方便实现.
//   - 所有 Send/Broadcast/Close 线程安全, 操作被 post 到 io_context.

#pragma once

#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601  // Win7+, Boost.Asio 要求
#endif

#include <atomic>
#include <chrono>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include <boost/asio.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/websocket.hpp>

namespace netio_servers {

namespace asio      = boost::asio;
namespace beast     = boost::beast;
namespace websocket = beast::websocket;
using tcp = asio::ip::tcp;

// 后台 io 线程, 托管 io_context
class IoRunner {
public:
    IoRunner()
        : work_(asio::make_work_guard(ioc_))
    {
        thread_ = std::thread([this] {
            try { ioc_.run(); } catch (...) {}
        });
    }
    ~IoRunner() { Stop(); }

    IoRunner(const IoRunner&) = delete;
    IoRunner& operator=(const IoRunner&) = delete;

    asio::io_context& io() { return ioc_; }

    void Stop() {
        if (stopped_.exchange(true)) return;
        work_.reset();
        ioc_.stop();
        if (thread_.joinable()) thread_.join();
    }

private:
    asio::io_context                                            ioc_;
    asio::executor_work_guard<asio::io_context::executor_type>  work_;
    std::thread                                                 thread_;
    std::atomic<bool>                                           stopped_{false};
};

// ─────────────────────────────────────────────────────────────
//  WebSocket (Beast)
// ─────────────────────────────────────────────────────────────

class WsSession : public std::enable_shared_from_this<WsSession> {
public:
    using MessageHandler = std::function<void(const std::string& sid, const std::string& text)>;
    using CloseHandler   = std::function<void(const std::string& sid)>;
    using OpenHandler    = std::function<void(const std::string& sid)>;

    WsSession(tcp::socket socket, MessageHandler onMsg, CloseHandler onClose)
        : ws_(std::move(socket))
        , onMsg_(std::move(onMsg))
        , onClose_(std::move(onClose))
    {
        std::ostringstream oss; oss << static_cast<void*>(this);
        sid_ = oss.str();
    }

    const std::string& id() const { return sid_; }

    // 必须在 Start() 之前设置. onOpen 会在 WS handshake 完成后 (而非 TCP accept 后) 触发,
    // 以避免调用方(SetOnOpen 回调里)向本 session 发送的首条帧被抢先写到 socket,
    // 造成"HTTP/1.1 101 Switching Protocols"响应之前就出现 WS 帧字节, 让标准 WS 客户端解析失败.
    void SetOnOpen(OpenHandler h) { onOpen_ = std::move(h); }

    void Start() {
        auto self = shared_from_this();
        ws_.set_option(websocket::stream_base::decorator(
            [](websocket::response_type& res) {
                res.set(beast::http::field::server, "IOUI-NETIO");
            }));
        ws_.async_accept([self](beast::error_code ec) {
            if (ec) { self->NotifyClose(); return; }
            if (self->onOpen_) self->onOpen_(self->sid_);
            self->DoRead();
        });
    }

    void Send(const std::string& text) {
        auto self = shared_from_this();
        asio::post(ws_.get_executor(), [self, text] {
            self->sendQueue_.push_back(text);
            if (self->sendQueue_.size() == 1) self->DoWrite();
        });
    }

    void Close() {
        auto self = shared_from_this();
        asio::post(ws_.get_executor(), [self] {
            beast::error_code ec;
            self->ws_.close(websocket::close_code::normal, ec);
        });
    }

private:
    void DoRead() {
        auto self = shared_from_this();
        ws_.async_read(buf_, [self](beast::error_code ec, std::size_t) {
            if (ec) { self->NotifyClose(); return; }
            std::string text = beast::buffers_to_string(self->buf_.data());
            self->buf_.consume(self->buf_.size());
            if (self->onMsg_) self->onMsg_(self->sid_, text);
            self->DoRead();
        });
    }

    void DoWrite() {
        auto self = shared_from_this();
        ws_.text(true);
        ws_.async_write(
            asio::buffer(sendQueue_.front()),
            [self](beast::error_code ec, std::size_t) {
                if (ec) { self->NotifyClose(); return; }
                self->sendQueue_.pop_front();
                if (!self->sendQueue_.empty()) self->DoWrite();
            });
    }

    void NotifyClose() {
        if (closed_.exchange(true)) return;
        if (onClose_) onClose_(sid_);
    }

    websocket::stream<tcp::socket> ws_;
    beast::flat_buffer             buf_;
    std::string                    sid_;
    std::deque<std::string>        sendQueue_;
    MessageHandler                 onMsg_;
    CloseHandler                   onClose_;
    OpenHandler                    onOpen_;
    std::atomic<bool>              closed_{false};
};

class BeastWsServer {
public:
    using MessageHandler = WsSession::MessageHandler;
    using OpenHandler    = std::function<void(const std::string& sid, const std::string& addr)>;
    using CloseHandler   = std::function<void(const std::string& sid)>;

    explicit BeastWsServer(asio::io_context& ioc) : acceptor_(ioc) {}

    void SetOnMessage(MessageHandler h) { onMsg_ = std::move(h); }
    void SetOnOpen   (OpenHandler h)    { onOpen_ = std::move(h); }
    void SetOnClose  (CloseHandler h)   { onClose_ = std::move(h); }

    bool Start(uint16_t port) {
        boost::system::error_code ec;
        tcp::endpoint ep(tcp::v4(), port);
        acceptor_.open(ep.protocol(), ec); if (ec) return false;
        acceptor_.set_option(asio::socket_base::reuse_address(true), ec);
        acceptor_.bind(ep, ec); if (ec) return false;
        acceptor_.listen(asio::socket_base::max_listen_connections, ec); if (ec) return false;
        DoAccept();
        return true;
    }

    void Stop() {
        boost::system::error_code ec;
        acceptor_.close(ec);
        std::vector<std::shared_ptr<WsSession>> snapshot;
        {
            std::lock_guard<std::mutex> lk(mu_);
            snapshot.assign(sessions_.begin(), sessions_.end());
            sessions_.clear();
        }
        for (auto& s : snapshot) s->Close();
    }

    void Broadcast(const std::string& text) {
        std::vector<std::shared_ptr<WsSession>> snapshot;
        {
            std::lock_guard<std::mutex> lk(mu_);
            snapshot.assign(sessions_.begin(), sessions_.end());
        }
        for (auto& s : snapshot) s->Send(text);
    }

    void SendTo(const std::string& sid, const std::string& text) {
        if (sid.empty()) { Broadcast(text); return; }
        std::shared_ptr<WsSession> target;
        {
            std::lock_guard<std::mutex> lk(mu_);
            for (auto& s : sessions_) if (s->id() == sid) { target = s; break; }
        }
        if (target) target->Send(text);
    }

    std::size_t ClientCount() {
        std::lock_guard<std::mutex> lk(mu_);
        return sessions_.size();
    }

private:
    void DoAccept() {
        acceptor_.async_accept(
            [this](boost::system::error_code ec, tcp::socket socket) {
                if (!ec) {
                    boost::system::error_code addrEc;
                    auto remote = socket.remote_endpoint(addrEc);
                    std::string addr = addrEc ? std::string() :
                        (remote.address().to_string() + ":" + std::to_string(remote.port()));
                    auto sess = std::make_shared<WsSession>(
                        std::move(socket), onMsg_,
                        [this](const std::string& sid) {
                            {
                                std::lock_guard<std::mutex> lk(mu_);
                                for (auto it = sessions_.begin(); it != sessions_.end(); ++it) {
                                    if ((*it)->id() == sid) { sessions_.erase(it); break; }
                                }
                            }
                            if (onClose_) onClose_(sid);
                        });
                    {
                        std::lock_guard<std::mutex> lk(mu_);
                        sessions_.insert(sess);
                    }
                    // onOpen 延迟到 WS handshake 完成后再触发 (WsSession::Start 内部),
                    // 这样 onOpen 回调里立刻发送的首帧不会抢在 "HTTP/1.1 101" 响应之前写出去.
                    auto onOpenCopy = onOpen_;
                    std::string addrCopy = addr;
                    if (onOpenCopy) {
                        sess->SetOnOpen([onOpenCopy, addrCopy](const std::string& sid) {
                            onOpenCopy(sid, addrCopy);
                        });
                    }
                    sess->Start();
                }
                if (acceptor_.is_open()) DoAccept();
            });
    }

    tcp::acceptor                              acceptor_;
    std::mutex                                 mu_;
    std::set<std::shared_ptr<WsSession>>       sessions_;
    MessageHandler                             onMsg_;
    OpenHandler                                onOpen_;
    CloseHandler                               onClose_;
};

// ─────────────────────────────────────────────────────────────
//  TCP (NDJSON 换行分隔帧)
// ─────────────────────────────────────────────────────────────

class TcpSession : public std::enable_shared_from_this<TcpSession> {
public:
    using MessageHandler = std::function<void(const std::string& sid, const std::string& text)>;
    using CloseHandler   = std::function<void(const std::string& sid)>;

    TcpSession(tcp::socket socket, MessageHandler onMsg, CloseHandler onClose)
        : socket_(std::move(socket))
        , onMsg_(std::move(onMsg))
        , onClose_(std::move(onClose))
    {
        std::ostringstream oss; oss << static_cast<void*>(this);
        sid_ = oss.str();
    }

    const std::string& id() const { return sid_; }

    void Start() { DoRead(); }

    void Send(const std::string& text) {
        auto self = shared_from_this();
        asio::post(socket_.get_executor(), [self, text] {
            std::string framed = text;
            if (framed.empty() || framed.back() != '\n') framed.push_back('\n');
            self->sendQueue_.push_back(std::move(framed));
            if (self->sendQueue_.size() == 1) self->DoWrite();
        });
    }

    void Close() {
        auto self = shared_from_this();
        asio::post(socket_.get_executor(), [self] {
            boost::system::error_code ec;
            self->socket_.close(ec);
        });
    }

private:
    void DoRead() {
        auto self = shared_from_this();
        asio::async_read_until(socket_, buf_, '\n',
            [self](boost::system::error_code ec, std::size_t) {
                if (ec) { self->NotifyClose(); return; }
                std::istream is(&self->buf_);
                std::string line;
                std::getline(is, line);
                if (!line.empty() && line.back() == '\r') line.pop_back();
                if (!line.empty() && self->onMsg_) self->onMsg_(self->sid_, line);
                self->DoRead();
            });
    }

    void DoWrite() {
        auto self = shared_from_this();
        asio::async_write(socket_, asio::buffer(sendQueue_.front()),
            [self](boost::system::error_code ec, std::size_t) {
                if (ec) { self->NotifyClose(); return; }
                self->sendQueue_.pop_front();
                if (!self->sendQueue_.empty()) self->DoWrite();
            });
    }

    void NotifyClose() {
        if (closed_.exchange(true)) return;
        if (onClose_) onClose_(sid_);
    }

    tcp::socket              socket_;
    asio::streambuf          buf_;
    std::string              sid_;
    std::deque<std::string>  sendQueue_;
    MessageHandler           onMsg_;
    CloseHandler             onClose_;
    std::atomic<bool>        closed_{false};
};

class AsioTcpServer {
public:
    using MessageHandler = TcpSession::MessageHandler;
    using OpenHandler    = std::function<void(const std::string& sid, const std::string& addr)>;
    using CloseHandler   = std::function<void(const std::string& sid)>;

    explicit AsioTcpServer(asio::io_context& ioc) : acceptor_(ioc) {}

    void SetOnMessage(MessageHandler h) { onMsg_ = std::move(h); }
    void SetOnOpen   (OpenHandler h)    { onOpen_ = std::move(h); }
    void SetOnClose  (CloseHandler h)   { onClose_ = std::move(h); }

    bool Start(uint16_t port) {
        boost::system::error_code ec;
        tcp::endpoint ep(tcp::v4(), port);
        acceptor_.open(ep.protocol(), ec); if (ec) return false;
        acceptor_.set_option(asio::socket_base::reuse_address(true), ec);
        acceptor_.bind(ep, ec); if (ec) return false;
        acceptor_.listen(asio::socket_base::max_listen_connections, ec); if (ec) return false;
        DoAccept();
        return true;
    }

    void Stop() {
        boost::system::error_code ec;
        acceptor_.close(ec);
        std::vector<std::shared_ptr<TcpSession>> snapshot;
        {
            std::lock_guard<std::mutex> lk(mu_);
            snapshot.assign(sessions_.begin(), sessions_.end());
            sessions_.clear();
        }
        for (auto& s : snapshot) s->Close();
    }

    void Broadcast(const std::string& text) {
        std::vector<std::shared_ptr<TcpSession>> snapshot;
        {
            std::lock_guard<std::mutex> lk(mu_);
            snapshot.assign(sessions_.begin(), sessions_.end());
        }
        for (auto& s : snapshot) s->Send(text);
    }

    void SendTo(const std::string& sid, const std::string& text) {
        if (sid.empty()) { Broadcast(text); return; }
        std::shared_ptr<TcpSession> target;
        {
            std::lock_guard<std::mutex> lk(mu_);
            for (auto& s : sessions_) if (s->id() == sid) { target = s; break; }
        }
        if (target) target->Send(text);
    }

    std::size_t ClientCount() {
        std::lock_guard<std::mutex> lk(mu_);
        return sessions_.size();
    }

private:
    void DoAccept() {
        acceptor_.async_accept(
            [this](boost::system::error_code ec, tcp::socket socket) {
                if (!ec) {
                    boost::system::error_code addrEc;
                    auto remote = socket.remote_endpoint(addrEc);
                    std::string addr = addrEc ? std::string() :
                        (remote.address().to_string() + ":" + std::to_string(remote.port()));
                    auto sess = std::make_shared<TcpSession>(
                        std::move(socket), onMsg_,
                        [this](const std::string& sid) {
                            {
                                std::lock_guard<std::mutex> lk(mu_);
                                for (auto it = sessions_.begin(); it != sessions_.end(); ++it) {
                                    if ((*it)->id() == sid) { sessions_.erase(it); break; }
                                }
                            }
                            if (onClose_) onClose_(sid);
                        });
                    {
                        std::lock_guard<std::mutex> lk(mu_);
                        sessions_.insert(sess);
                    }
                    if (onOpen_) onOpen_(sess->id(), addr);
                    sess->Start();
                }
                if (acceptor_.is_open()) DoAccept();
            });
    }

    tcp::acceptor                              acceptor_;
    std::mutex                                 mu_;
    std::set<std::shared_ptr<TcpSession>>      sessions_;
    MessageHandler                             onMsg_;
    OpenHandler                                onOpen_;
    CloseHandler                               onClose_;
};

// ─────────────────────────────────────────────────────────────
//  出站客户端 (阶段 2)
//  - 懒连接, 断线指数退避重连 (上限 30s)
//  - 线程安全 Send: 未连时丢弃 (除非 queueWhenOffline=true, 默认 true)
//  - 与 server session 对称的回调: onConnect/onDisconnect/onMessage
// ─────────────────────────────────────────────────────────────

class BeastWsClient : public std::enable_shared_from_this<BeastWsClient> {
public:
    using MessageHandler    = std::function<void(const std::string& text)>;
    using ConnectHandler    = std::function<void()>;
    using DisconnectHandler = std::function<void()>;

    BeastWsClient(asio::io_context& ioc, std::string host, uint16_t port, std::string path = "/ws")
        : ioc_(ioc), resolver_(ioc), timer_(ioc)
        , host_(std::move(host)), port_(port), path_(std::move(path))
    {}

    const std::string& addr() const { return addrCached_; }

    void SetOnMessage   (MessageHandler h)    { onMsg_ = std::move(h); }
    void SetOnConnect   (ConnectHandler h)    { onConnect_ = std::move(h); }
    void SetOnDisconnect(DisconnectHandler h) { onDisconnect_ = std::move(h); }

    void Start() {
        addrCached_ = host_ + ":" + std::to_string(port_);
        stopped_ = false;
        auto self = shared_from_this();
        asio::post(ioc_, [self] { self->DoResolve(); });
    }

    void Stop() {
        stopped_ = true;
        auto self = shared_from_this();
        asio::post(ioc_, [self] {
            beast::error_code ec;
            self->timer_.cancel(ec);
            if (self->ws_) { self->ws_->close(websocket::close_code::going_away, ec); self->ws_.reset(); }
        });
    }

    void Send(const std::string& text) {
        auto self = shared_from_this();
        asio::post(ioc_, [self, text] {
            self->sendQueue_.push_back(text);
            if (!self->connected_) return;
            if (self->sendQueue_.size() == 1) self->DoWrite();
        });
    }

    bool IsConnected() const { return connected_.load(); }

private:
    void DoResolve() {
        if (stopped_) return;
        auto self = shared_from_this();
        resolver_.async_resolve(host_, std::to_string(port_),
            [self](beast::error_code ec, tcp::resolver::results_type results) {
                if (self->stopped_) return;
                if (ec) { self->ScheduleReconnect(); return; }
                self->DoConnect(results);
            });
    }

    void DoConnect(tcp::resolver::results_type results) {
        auto self = shared_from_this();
        ws_ = std::make_unique<websocket::stream<tcp::socket>>(ioc_);
        asio::async_connect(ws_->next_layer(), results,
            [self](beast::error_code ec, const tcp::endpoint&) {
                if (self->stopped_) return;
                if (ec) { self->ws_.reset(); self->ScheduleReconnect(); return; }
                self->ws_->async_handshake(self->host_, self->path_,
                    [self](beast::error_code ec2) {
                        if (self->stopped_) return;
                        if (ec2) { self->ws_.reset(); self->ScheduleReconnect(); return; }
                        self->connected_ = true;
                        self->backoffMs_ = 500;
                        if (self->onConnect_) self->onConnect_();
                        self->DoRead();
                        if (!self->sendQueue_.empty()) self->DoWrite();
                    });
            });
    }

    void DoRead() {
        auto self = shared_from_this();
        ws_->async_read(buf_, [self](beast::error_code ec, std::size_t) {
            if (self->stopped_) return;
            if (ec) { self->HandleDisconnect(); return; }
            std::string text = beast::buffers_to_string(self->buf_.data());
            self->buf_.consume(self->buf_.size());
            if (self->onMsg_) self->onMsg_(text);
            self->DoRead();
        });
    }

    void DoWrite() {
        auto self = shared_from_this();
        ws_->text(true);
        ws_->async_write(asio::buffer(sendQueue_.front()),
            [self](beast::error_code ec, std::size_t) {
                if (self->stopped_) return;
                if (ec) { self->HandleDisconnect(); return; }
                self->sendQueue_.pop_front();
                if (!self->sendQueue_.empty()) self->DoWrite();
            });
    }

    void HandleDisconnect() {
        if (!connected_.exchange(false)) return;
        if (onDisconnect_) onDisconnect_();
        beast::error_code ec;
        if (ws_) { ws_->close(websocket::close_code::abnormal, ec); ws_.reset(); }
        ScheduleReconnect();
    }

    void ScheduleReconnect() {
        if (stopped_) return;
        auto self = shared_from_this();
        timer_.expires_after(std::chrono::milliseconds(backoffMs_));
        backoffMs_ = std::min(backoffMs_ * 2, 30000);
        timer_.async_wait([self](beast::error_code ec) {
            if (ec || self->stopped_) return;
            self->DoResolve();
        });
    }

    asio::io_context&                                ioc_;
    tcp::resolver                                    resolver_;
    asio::steady_timer                               timer_;
    std::unique_ptr<websocket::stream<tcp::socket>>  ws_;
    beast::flat_buffer                               buf_;
    std::deque<std::string>                          sendQueue_;
    std::string                                      host_;
    uint16_t                                         port_;
    std::string                                      path_;
    std::string                                      addrCached_;
    int                                              backoffMs_ = 500;
    std::atomic<bool>                                connected_{false};
    std::atomic<bool>                                stopped_{false};
    MessageHandler                                   onMsg_;
    ConnectHandler                                   onConnect_;
    DisconnectHandler                                onDisconnect_;
};

class AsioTcpClient : public std::enable_shared_from_this<AsioTcpClient> {
public:
    using MessageHandler    = std::function<void(const std::string& text)>;
    using ConnectHandler    = std::function<void()>;
    using DisconnectHandler = std::function<void()>;

    AsioTcpClient(asio::io_context& ioc, std::string host, uint16_t port)
        : ioc_(ioc), resolver_(ioc), timer_(ioc), host_(std::move(host)), port_(port)
    {}

    const std::string& addr() const { return addrCached_; }

    void SetOnMessage   (MessageHandler h)    { onMsg_ = std::move(h); }
    void SetOnConnect   (ConnectHandler h)    { onConnect_ = std::move(h); }
    void SetOnDisconnect(DisconnectHandler h) { onDisconnect_ = std::move(h); }

    void Start() {
        addrCached_ = host_ + ":" + std::to_string(port_);
        stopped_ = false;
        auto self = shared_from_this();
        asio::post(ioc_, [self] { self->DoResolve(); });
    }

    void Stop() {
        stopped_ = true;
        auto self = shared_from_this();
        asio::post(ioc_, [self] {
            boost::system::error_code ec;
            self->timer_.cancel(ec);
            if (self->socket_) { self->socket_->close(ec); self->socket_.reset(); }
        });
    }

    void Send(const std::string& text) {
        auto self = shared_from_this();
        asio::post(ioc_, [self, text] {
            std::string framed = text;
            if (framed.empty() || framed.back() != '\n') framed.push_back('\n');
            self->sendQueue_.push_back(std::move(framed));
            if (!self->connected_) return;
            if (self->sendQueue_.size() == 1) self->DoWrite();
        });
    }

    bool IsConnected() const { return connected_.load(); }

private:
    void DoResolve() {
        if (stopped_) return;
        auto self = shared_from_this();
        resolver_.async_resolve(host_, std::to_string(port_),
            [self](boost::system::error_code ec, tcp::resolver::results_type results) {
                if (self->stopped_) return;
                if (ec) { self->ScheduleReconnect(); return; }
                self->DoConnect(results);
            });
    }

    void DoConnect(tcp::resolver::results_type results) {
        auto self = shared_from_this();
        socket_ = std::make_unique<tcp::socket>(ioc_);
        asio::async_connect(*socket_, results,
            [self](boost::system::error_code ec, const tcp::endpoint&) {
                if (self->stopped_) return;
                if (ec) { self->socket_.reset(); self->ScheduleReconnect(); return; }
                self->connected_ = true;
                self->backoffMs_ = 500;
                if (self->onConnect_) self->onConnect_();
                self->DoRead();
                if (!self->sendQueue_.empty()) self->DoWrite();
            });
    }

    void DoRead() {
        auto self = shared_from_this();
        asio::async_read_until(*socket_, buf_, '\n',
            [self](boost::system::error_code ec, std::size_t) {
                if (self->stopped_) return;
                if (ec) { self->HandleDisconnect(); return; }
                std::istream is(&self->buf_);
                std::string line;
                std::getline(is, line);
                if (!line.empty() && line.back() == '\r') line.pop_back();
                if (!line.empty() && self->onMsg_) self->onMsg_(line);
                self->DoRead();
            });
    }

    void DoWrite() {
        auto self = shared_from_this();
        asio::async_write(*socket_, asio::buffer(sendQueue_.front()),
            [self](boost::system::error_code ec, std::size_t) {
                if (self->stopped_) return;
                if (ec) { self->HandleDisconnect(); return; }
                self->sendQueue_.pop_front();
                if (!self->sendQueue_.empty()) self->DoWrite();
            });
    }

    void HandleDisconnect() {
        if (!connected_.exchange(false)) return;
        if (onDisconnect_) onDisconnect_();
        boost::system::error_code ec;
        if (socket_) { socket_->close(ec); socket_.reset(); }
        ScheduleReconnect();
    }

    void ScheduleReconnect() {
        if (stopped_) return;
        auto self = shared_from_this();
        timer_.expires_after(std::chrono::milliseconds(backoffMs_));
        backoffMs_ = std::min(backoffMs_ * 2, 30000);
        timer_.async_wait([self](boost::system::error_code ec) {
            if (ec || self->stopped_) return;
            self->DoResolve();
        });
    }

    asio::io_context&                ioc_;
    tcp::resolver                    resolver_;
    asio::steady_timer               timer_;
    std::unique_ptr<tcp::socket>     socket_;
    asio::streambuf                  buf_;
    std::deque<std::string>          sendQueue_;
    std::string                      host_;
    uint16_t                         port_;
    std::string                      addrCached_;
    int                              backoffMs_ = 500;
    std::atomic<bool>                connected_{false};
    std::atomic<bool>                stopped_{false};
    MessageHandler                   onMsg_;
    ConnectHandler                   onConnect_;
    DisconnectHandler                onDisconnect_;
};

} // namespace netio_servers
