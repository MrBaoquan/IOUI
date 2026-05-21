/** Minimal RFC 6455 WebSocket server (text frames only)
 *  Self-contained, header-only; depends only on Winsock2 + bcrypt.
 *  Intended for NETIO plugin single-process use.
 *
 *  Features:
 *    - HTTP Upgrade handshake (RFC 6455)
 *    - Text frames (opcode 0x1) with payload up to 2^63-1
 *    - Control frames: close (0x8), ping (0x9 → auto pong), pong (0xA, ignored)
 *    - Defragments continuation frames into a single message
 *    - Server-to-client frames are unmasked (per spec)
 *    - Multi-client: one accept thread + one recv thread per client
 *
 *  Limitations (by design, keep it small):
 *    - No TLS, no permessage-deflate, no subprotocol negotiation
 *    - Binary frames are treated like text (forwarded as UTF-8 bytes)
 *
 *  Author: IODevice project, 2026
 */
#pragma once

#include "IOUIPlatform.h"

#if !IOUI_PLATFORM_WINDOWS
#error "WsServer.hpp is Windows-only legacy code. Use NetIoServers.hpp for cross-platform NETIO builds."
#endif

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <bcrypt.h>

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#pragma comment(lib, "ws2_32.lib")
#pragma comment(lib, "bcrypt.lib")

namespace ws_min {

// ── base64 ──────────────────────────────────────────────────
inline std::string Base64Encode(const uint8_t* data, size_t len) {
    static const char tbl[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((len + 2) / 3) * 4);
    for (size_t i = 0; i < len; i += 3) {
        uint32_t n = uint32_t(data[i]) << 16;
        if (i + 1 < len) n |= uint32_t(data[i + 1]) << 8;
        if (i + 2 < len) n |= uint32_t(data[i + 2]);
        out.push_back(tbl[(n >> 18) & 0x3F]);
        out.push_back(tbl[(n >> 12) & 0x3F]);
        out.push_back(i + 1 < len ? tbl[(n >> 6) & 0x3F] : '=');
        out.push_back(i + 2 < len ? tbl[n & 0x3F]       : '=');
    }
    return out;
}

// ── SHA1 via bcrypt ─────────────────────────────────────────
inline bool Sha1(const std::string& in, uint8_t out20[20]) {
    BCRYPT_ALG_HANDLE hAlg = nullptr;
    if (BCryptOpenAlgorithmProvider(&hAlg, BCRYPT_SHA1_ALGORITHM, nullptr, 0) != 0)
        return false;
    BCRYPT_HASH_HANDLE hHash = nullptr;
    bool ok = false;
    if (BCryptCreateHash(hAlg, &hHash, nullptr, 0, nullptr, 0, 0) == 0) {
        if (BCryptHashData(hHash, (PUCHAR)in.data(), (ULONG)in.size(), 0) == 0 &&
            BCryptFinishHash(hHash, out20, 20, 0) == 0) {
            ok = true;
        }
        BCryptDestroyHash(hHash);
    }
    BCryptCloseAlgorithmProvider(hAlg, 0);
    return ok;
}

// ── HTTP helper: split lines & case-insensitive header lookup ───
inline std::string ToLower(std::string s) {
    for (auto& c : s) c = (char)tolower((unsigned char)c);
    return s;
}

struct HttpRequest {
    std::string method;
    std::string path;
    std::unordered_map<std::string, std::string> headers; // key lower-cased
};

inline bool ParseHttpRequest(const std::string& buf, HttpRequest& req) {
    size_t pos = buf.find("\r\n");
    if (pos == std::string::npos) return false;
    // First line: METHOD SP PATH SP HTTP/1.1
    std::string line = buf.substr(0, pos);
    size_t sp1 = line.find(' ');
    size_t sp2 = line.find(' ', sp1 + 1);
    if (sp1 == std::string::npos || sp2 == std::string::npos) return false;
    req.method = line.substr(0, sp1);
    req.path   = line.substr(sp1 + 1, sp2 - sp1 - 1);

    size_t p = pos + 2;
    while (p < buf.size()) {
        size_t e = buf.find("\r\n", p);
        if (e == std::string::npos || e == p) break; // end of headers
        std::string h = buf.substr(p, e - p);
        size_t c = h.find(':');
        if (c != std::string::npos) {
            std::string key = ToLower(h.substr(0, c));
            std::string val = h.substr(c + 1);
            // trim leading space
            size_t i = 0; while (i < val.size() && (val[i] == ' ' || val[i] == '\t')) ++i;
            req.headers[key] = val.substr(i);
        }
        p = e + 2;
    }
    return true;
}

// ── Server ──────────────────────────────────────────────────
class WsServer {
public:
    using OnMessage = std::function<void(const std::string& sid, const std::string& text)>;

    WsServer() = default;
    ~WsServer() { Stop(); }

    // Non-blocking: spins up accept thread. Returns false on bind/listen error.
    bool Start(uint16_t port, const std::string& path, int /*maxClients*/ = 16) {
        WSADATA wsaData;
        WSAStartup(MAKEWORD(2, 2), &wsaData); // ref-counted, safe if already started
        wsaInited_ = true;

        path_ = path.empty() ? "/" : path;

        listenSock_ = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (listenSock_ == INVALID_SOCKET) return false;
        BOOL opt = TRUE;
        setsockopt(listenSock_, SOL_SOCKET, SO_REUSEADDR, (char*)&opt, sizeof(opt));

        sockaddr_in a{};
        a.sin_family      = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_ANY);
        a.sin_port        = htons(port);
        if (bind(listenSock_, (sockaddr*)&a, sizeof(a)) == SOCKET_ERROR) {
            closesocket(listenSock_); listenSock_ = INVALID_SOCKET; return false;
        }
        if (listen(listenSock_, SOMAXCONN) == SOCKET_ERROR) {
            closesocket(listenSock_); listenSock_ = INVALID_SOCKET; return false;
        }
        running_ = true;
        acceptTh_ = std::thread([this]{ AcceptLoop(); });
        return true;
    }

    void Stop() {
        if (!running_.exchange(false)) {
            if (wsaInited_) { WSACleanup(); wsaInited_ = false; }
            return;
        }
        if (listenSock_ != INVALID_SOCKET) {
            closesocket(listenSock_);
            listenSock_ = INVALID_SOCKET;
        }
        if (acceptTh_.joinable()) acceptTh_.join();

        // Close all client sockets, then join threads
        {
            std::lock_guard<std::mutex> lk(mtx_);
            for (auto& [sid, cs] : clients_) {
                if (cs->sock != INVALID_SOCKET) closesocket(cs->sock);
                cs->sock = INVALID_SOCKET;
            }
        }
        // Wait for client threads to finish
        for (;;) {
            std::thread t;
            {
                std::lock_guard<std::mutex> lk(mtx_);
                if (clients_.empty()) break;
                auto it = clients_.begin();
                t = std::move(it->second->th);
                clients_.erase(it);
            }
            if (t.joinable()) t.join();
        }
        if (wsaInited_) { WSACleanup(); wsaInited_ = false; }
    }

    void SetOnMessage(OnMessage cb) { onMsg_ = std::move(cb); }

    // sid == "" → broadcast to all clients. Returns number of clients sent.
    int Send(const std::string& sid, const std::string& text) {
        std::vector<uint8_t> frame = BuildTextFrame(text);
        int n = 0;
        std::lock_guard<std::mutex> lk(mtx_);
        for (auto& [k, cs] : clients_) {
            if (!sid.empty() && sid != k) continue;
            if (cs->sock == INVALID_SOCKET) continue;
            if (SendAll(cs->sock, frame.data(), (int)frame.size())) ++n;
        }
        return n;
    }

    size_t ClientCount() {
        std::lock_guard<std::mutex> lk(mtx_);
        return clients_.size();
    }

private:
    struct Client {
        SOCKET       sock = INVALID_SOCKET;
        std::string  sid;    // "ip:port"
        std::thread  th;
    };

    void AcceptLoop() {
        while (running_) {
            sockaddr_in peer{}; int plen = sizeof(peer);
            SOCKET s = accept(listenSock_, (sockaddr*)&peer, &plen);
            if (s == INVALID_SOCKET) {
                if (!running_) break;
                continue;
            }
            char ip[64]{}; inet_ntop(AF_INET, &peer.sin_addr, ip, sizeof(ip));
            std::string sid = std::string(ip) + ":" + std::to_string(ntohs(peer.sin_port));

            auto cs = std::make_shared<Client>();
            cs->sock = s;
            cs->sid  = sid;
            {
                std::lock_guard<std::mutex> lk(mtx_);
                clients_[sid] = cs;
            }
            // Each client gets its own blocking recv thread
            cs->th = std::thread([this, cs]{
                ClientLoop(cs);
                // Remove after done
                std::lock_guard<std::mutex> lk(mtx_);
                auto it = clients_.find(cs->sid);
                if (it != clients_.end() && it->second.get() == cs.get()) {
                    // Detach self-thread before erase (otherwise we'd join-self)
                    if (cs->th.joinable()) cs->th.detach();
                    clients_.erase(it);
                }
            });
        }
    }

    void ClientLoop(std::shared_ptr<Client> cs) {
        // ── Handshake: read HTTP request up to \r\n\r\n ──
        std::string buf;
        char tmp[2048];
        for (int guard = 0; guard < 32; ++guard) {
            int n = recv(cs->sock, tmp, sizeof(tmp), 0);
            if (n <= 0) { CloseClient(cs); return; }
            buf.append(tmp, tmp + n);
            if (buf.find("\r\n\r\n") != std::string::npos) break;
            if (buf.size() > 16 * 1024) { CloseClient(cs); return; }
        }
        HttpRequest req;
        if (!ParseHttpRequest(buf, req)) { CloseClient(cs); return; }

        // Path check (optional: accept any if path_ == "*")
        if (path_ != "*" && req.path != path_) {
            const char* r = "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\n\r\n";
            send(cs->sock, r, (int)strlen(r), 0);
            CloseClient(cs); return;
        }

        auto itU = req.headers.find("upgrade");
        auto itK = req.headers.find("sec-websocket-key");
        if (itU == req.headers.end() || ToLower(itU->second).find("websocket") == std::string::npos ||
            itK == req.headers.end()) {
            const char* r = "HTTP/1.1 400 Bad Request\r\nContent-Length: 0\r\n\r\n";
            send(cs->sock, r, (int)strlen(r), 0);
            CloseClient(cs); return;
        }

        // Compute Sec-WebSocket-Accept = base64(sha1(key + GUID))
        const std::string GUID = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
        uint8_t digest[20];
        if (!Sha1(itK->second + GUID, digest)) { CloseClient(cs); return; }
        std::string accept = Base64Encode(digest, 20);

        std::string resp =
            "HTTP/1.1 101 Switching Protocols\r\n"
            "Upgrade: websocket\r\n"
            "Connection: Upgrade\r\n"
            "Sec-WebSocket-Accept: " + accept + "\r\n\r\n";
        if (!SendAll(cs->sock, (const uint8_t*)resp.data(), (int)resp.size())) {
            CloseClient(cs); return;
        }

        // ── Frame loop ──
        std::vector<uint8_t> msg;
        int fragOp = 0; // 0x1 text or 0x2 binary being assembled
        while (running_) {
            uint8_t h[2];
            if (!RecvAll(cs->sock, h, 2)) break;
            bool fin    = (h[0] & 0x80) != 0;
            uint8_t op  = h[0] & 0x0F;
            bool mask   = (h[1] & 0x80) != 0;
            uint64_t len = h[1] & 0x7F;
            if (len == 126) {
                uint8_t ext[2];
                if (!RecvAll(cs->sock, ext, 2)) break;
                len = (uint64_t(ext[0]) << 8) | ext[1];
            } else if (len == 127) {
                uint8_t ext[8];
                if (!RecvAll(cs->sock, ext, 8)) break;
                len = 0;
                for (int i = 0; i < 8; ++i) len = (len << 8) | ext[i];
            }
            uint8_t mk[4] = {0,0,0,0};
            if (mask) {
                if (!RecvAll(cs->sock, mk, 4)) break;
            }
            if (len > 64 * 1024 * 1024) break; // 64 MiB hard cap
            std::vector<uint8_t> payload(len);
            if (len > 0 && !RecvAll(cs->sock, payload.data(), (int)len)) break;
            if (mask) {
                for (uint64_t i = 0; i < len; ++i) payload[i] ^= mk[i & 3];
            }

            if (op == 0x8) { // close
                // Echo close
                uint8_t close_frame[2] = { 0x88, 0x00 };
                SendAll(cs->sock, close_frame, 2);
                break;
            } else if (op == 0x9) { // ping → pong
                std::vector<uint8_t> pong = BuildControlFrame(0xA, payload);
                SendAll(cs->sock, pong.data(), (int)pong.size());
                continue;
            } else if (op == 0xA) { // pong
                continue;
            } else if (op == 0x1 || op == 0x2) { // text/binary start
                if (!msg.empty()) msg.clear();
                fragOp = op;
                msg.insert(msg.end(), payload.begin(), payload.end());
            } else if (op == 0x0) { // continuation
                msg.insert(msg.end(), payload.begin(), payload.end());
            } else {
                break; // unknown opcode
            }

            if (fin && (op == 0x0 || op == 0x1 || op == 0x2)) {
                if (onMsg_) {
                    std::string text(msg.begin(), msg.end());
                    try { onMsg_(cs->sid, text); } catch (...) {}
                }
                msg.clear();
                fragOp = 0;
            }
        }
        CloseClient(cs);
    }

    void CloseClient(std::shared_ptr<Client> cs) {
        if (cs->sock != INVALID_SOCKET) {
            shutdown(cs->sock, SD_BOTH);
            closesocket(cs->sock);
            cs->sock = INVALID_SOCKET;
        }
    }

    static bool RecvAll(SOCKET s, uint8_t* buf, int len) {
        int got = 0;
        while (got < len) {
            int n = recv(s, (char*)buf + got, len - got, 0);
            if (n <= 0) return false;
            got += n;
        }
        return true;
    }
    static bool SendAll(SOCKET s, const uint8_t* buf, int len) {
        int sent = 0;
        while (sent < len) {
            int n = send(s, (const char*)buf + sent, len - sent, 0);
            if (n <= 0) return false;
            sent += n;
        }
        return true;
    }

    static std::vector<uint8_t> BuildTextFrame(const std::string& text) {
        std::vector<uint8_t> f;
        f.reserve(text.size() + 10);
        f.push_back(0x81); // FIN=1, opcode=0x1 text
        size_t n = text.size();
        if (n < 126) {
            f.push_back((uint8_t)n);
        } else if (n <= 0xFFFF) {
            f.push_back(126);
            f.push_back((uint8_t)((n >> 8) & 0xFF));
            f.push_back((uint8_t)(n & 0xFF));
        } else {
            f.push_back(127);
            for (int i = 7; i >= 0; --i) f.push_back((uint8_t)((n >> (i * 8)) & 0xFF));
        }
        f.insert(f.end(), text.begin(), text.end());
        return f;
    }

    static std::vector<uint8_t> BuildControlFrame(uint8_t op, const std::vector<uint8_t>& payload) {
        std::vector<uint8_t> f;
        f.push_back(0x80 | (op & 0x0F));
        f.push_back((uint8_t)payload.size()); // control frames ≤ 125
        f.insert(f.end(), payload.begin(), payload.end());
        return f;
    }

    std::atomic<bool>     running_{false};
    bool                  wsaInited_ = false;
    SOCKET                listenSock_ = INVALID_SOCKET;
    std::thread           acceptTh_;
    std::string           path_ = "/";
    OnMessage             onMsg_;
    std::mutex            mtx_;
    std::unordered_map<std::string, std::shared_ptr<Client>> clients_;
};

} // namespace ws_min
