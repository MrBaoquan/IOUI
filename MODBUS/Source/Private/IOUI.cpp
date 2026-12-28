/** Copyright (c) 2018 Hefei And Technology Co.,Ltd
 *  Author: MrBaoquan
 *  CreateTime: 2018-5-16 10:44
 *  Email: mrma617@gmail.com
 */

#include <stdlib.h>
#include <stdio.h>
#include <vector>
#include <map>
#include <thread>
#include <mutex>
#include <algorithm>
#include <string>
#include <memory>
#include <queue>
#include <atomic>
#include <set>
#include <chrono>
#include <condition_variable>

// Winsock 必须位于任何 windows.h 之前（Modbus RTU over TCP 使用原始 TCP socket 传输）
#include <winsock2.h>
#include <ws2tcpip.h>
#pragma comment(lib, "ws2_32.lib")

#include "IOUI.h"
#include "Paths.hpp"
#include "modbus/modbus.h"
#include "mIni/mini/ini.h"
#include "Util.hpp"
#include "ExpressionParser/ExpressionParser.h"

#pragma comment(lib,"modbus.lib")

DeviceInfo devInfo;

IOUI_API DeviceInfo* __stdcall Initialize()
{
    // 初始化 Winsock（RTU-over-TCP 原始 socket 传输需要；失败不影响纯串口/TCP-MBAP 使用）
    WSADATA wsaData;
    WSAStartup(MAKEWORD(2, 2), &wsaData);

    devInfo.InputCount = 255;
    devInfo.OutputCount = 255;
    devInfo.AxisCount = 255;
    return &devInfo;
}

// 单个通道的配置
struct ChannelConfig {
    int address;           // 寄存器起始地址
    std::string dataType;  // 数据类型: uint16, int16, uint32, int32, float32
    std::string byteOrder; // 字节序: AB, BA
    int funcCode;          // 功能码
    
    // 预编译表达式（必需）
    std::shared_ptr<CompiledExpression> compiledExpr;
    
    ChannelConfig() 
        : address(0), dataType("uint16"), byteOrder("AB"), funcCode(0x04) {}
};

struct ModbusArgs
{
public:
    int SlaveAddr;
    int DIFuncCode;
    int DIReadAddr;
    int DIReadCount;
    int AIFuncCode;
    int TimeoutMs;         // 超时(ms)
    int RetryWaitMs;       // 重试等待(ms)
    int DoAddr;            // DO写操作起始地址偏移
    int PollIntervalMs;    // 轮询间隔(ms) - 每轮读取完成后的等待时间
    int CommandIntervalMs; // 命令间隔(ms) - 连续读取命令之间的间隔
    int DefaultDoFunc;     // 默认DO功能码
    int MaxConsecutiveFailures; // 断线检测阈值 - 连续失败多少次判定为断线
    
    // AI通道映射配置（统一格式）
    std::map<int, ChannelConfig> channelConfigs;

    ModbusArgs() {
        SlaveAddr = 1;
        DIReadAddr = 0;
        DIReadCount = 0;
        AIFuncCode = 0x04;
        TimeoutMs = 100;
        RetryWaitMs = 20;
        PollIntervalMs = 100;     // 默认100ms轮询一次
        CommandIntervalMs = 10;   // 默认命令间隔10ms
        DoAddr = 0;
        DefaultDoFunc = 5;
        MaxConsecutiveFailures = 3; // 默认连续失败3次判定为断线
    }
};

struct WriteTask {
    int writeType;   // 5=写线圈, 6=写寄存器
    int writeAddr;
    int writeData;
};

std::map<uint8, modbus_t*> g_ctxs;
std::map<uint8, ModbusArgs> g_args;

std::map<uint8, uint16_t*> g_readAIData;
std::map<uint8, uint8_t*> g_readDIData;
std::map<uint8, int> g_diReadCount;
std::map<uint8, int> g_aiReadCount;

// 用于保护读取数据的互斥锁（修复读写线程数据竞争）
std::map<uint8, std::mutex> g_dataMutexes;

std::map<uint8, std::queue<WriteTask>> g_writeQueues;
std::map<uint8, std::mutex> g_queueMutexes;
std::map<uint8, std::condition_variable> g_writeQueueConditions;

// --- 新增：以共享连接Key为单位管理互斥锁，保证共享连接线程安全 ---
std::map<std::string, std::mutex> g_connectionMutexes;

std::map<int, std::vector<short>> lastDOStatusMap;

std::map<std::string, modbus_t*> g_connectionMap;
std::map<std::string, int> g_connectionRefCount;
std::map<uint8, std::string> g_deviceConnectionKey;

std::mutex connectionMutex;

// --- 驱动类型 ---
enum ModbusDriverType {
    MODBUS_DRIVER_RTU = 0,       // 串口 Modbus-RTU（libmodbus 串口后端）
    MODBUS_DRIVER_TCP = 1,       // 以太网 Modbus-TCP（libmodbus TCP 后端，MBAP 帧）
    MODBUS_DRIVER_RTU_TCP = 2,   // 以太网承载 Modbus-RTU（网口 + RTU 帧，串口服务器透传）
};
std::map<uint8, int> g_driverTypes;  // deviceIndex -> ModbusDriverType

// --- Modbus RTU over TCP 原始传输（WinSock） ---
// 现场：设备/串口服务器网口引出，但协议是 Modbus-RTU（帧含 CRC16、无 MBAP 头）。
// libmodbus 3.1.1 的 Windows RTU 后端用 HANDLE(WriteFile/ReadFile) 操作串口，
// 不能把 TCP socket 塞进 modbus_set_socket，因此这里用原始 Winsock + RTU 帧自行实现。
struct RtuTcpConnection {
    SOCKET sock = INVALID_SOCKET;
    std::string ip;
    int port = 502;
    int timeoutMs = 100;
};
std::map<std::string, RtuTcpConnection> g_rtuTcpConnections;  // connectionKey -> 共享连接
std::map<std::string, int> g_rtuTcpRefCount;                  // connectionKey -> 引用计数

std::shared_ptr<mINI::INIFile> g_iniFile = nullptr;
std::shared_ptr<mINI::INIStructure> g_iniStructure = nullptr;

// 全局表达式解析器
ExpressionParser g_exprParser;

template<typename Func>
int execModbusWithRetry(Func func, int maxRetries, int retryDelayMs) {
    int ret = -1;
    for (int i = 0; i <= maxRetries; ++i) {
        ret = func();
        if (ret != -1) return ret;
        if (i < maxRetries) std::this_thread::sleep_for(std::chrono::milliseconds(retryDelayMs));
    }
    return ret;
}

// 新增：线程管理和退出控制
std::map<uint8, std::thread> g_threads;
std::map<uint8, std::atomic<bool>> g_stopFlags;

// 新增：连接状态管理（断线重连机制）
enum class ConnectionState {
    Connected,      // 已连接
    Disconnected,   // 已断线
    Reconnecting    // 重连中
};

std::map<uint8, ConnectionState> g_connectionStates;
std::map<uint8, int> g_consecutiveFailures;  // 连续失败次数
std::map<uint8, std::chrono::steady_clock::time_point> g_lastReconnectAttempt;

// 断线检测和重连配置
const int RECONNECT_INTERVAL_MS = 5000;      // 5秒尝试一次重连
const int RECONNECT_FAST_RETRY_MS = 100;     // 断线后快速等待时间
const int MAX_WRITE_RETRIES = 2;             // 写操作最大重试次数（降低阻塞时间）

// 辅助函数：解析通道配置字符串
// 格式: 地址, 数据类型[, 表达式][, 字节序][, 功能码]
// 默认值: 表达式=x (无缩放), 字节序=AB, 功能码=defaultFuncCode
ChannelConfig parseChannelConfig(const std::string& configStr, int defaultFuncCode) {
    ChannelConfig config;
    config.byteOrder = "AB";       // 默认大端序
    config.funcCode = defaultFuncCode;  // 默认功能码
    
    // 分割字符串: "0x0000, uint16" 或 "0x0000, uint16, encoder_angle" 或 "0x0000, uint16, {x*360/1024}, BA, 0x04"
    std::vector<std::string> parts;
    std::stringstream ss(configStr);
    std::string item;
    while (std::getline(ss, item, ',')) {
        // 去除前后空格
        item.erase(0, item.find_first_not_of(" \t\r\n"));
        item.erase(item.find_last_not_of(" \t\r\n") + 1);
        if (!item.empty()) {
            parts.push_back(item);
        }
    }
    
    // 必需参数
    if (parts.size() >= 1) {
        config.address = std::stoi(parts[0], nullptr, 0);  // 支持0x前缀
    }
    if (parts.size() >= 2) {
        config.dataType = parts[1];
    }
    
    // 可选参数：表达式（如果未指定，默认为 "x"，即不缩放）
    std::string exprStr = "x";
    if (parts.size() >= 3) {
        exprStr = parts[2];
    }
    
    // 编译表达式
    auto expr = g_exprParser.parse(exprStr);
    if (expr && expr->isCompiled()) {
        config.compiledExpr = expr;
    } else {
        // 表达式编译失败，记录错误并使用默认表达式 "x"
        std::string errMsg = expr ? expr->getError() : "parse() returned nullptr";
        fprintf(stderr, "[MODBUS] Expression compile failed for '%s': %s\n", exprStr.c_str(), errMsg.c_str());
        
        // 尝试使用默认表达式 "x"
        auto defaultExpr = g_exprParser.parse("x");
        if (defaultExpr && defaultExpr->isCompiled()) {
            config.compiledExpr = defaultExpr;
        } else {
            // 如果连默认表达式都失败，创建一个恒等表达式
            config.compiledExpr = std::make_shared<CompiledExpression>();
            if (!config.compiledExpr->compile("x")) {
                // 这种情况理论上不应该发生，但为了安全起见
                fprintf(stderr, "[MODBUS] CRITICAL: Cannot compile even default expression 'x'\n");
            }
        }
    }
    
    if (parts.size() >= 4) {
        config.byteOrder = parts[3];  // 字节序
    }
    if (parts.size() >= 5) {
        config.funcCode = std::stoi(parts[4], nullptr, 0);  // 功能码
    }
    
    return config;
}

// 辅助函数：获取数据类型需要的寄存器数量
int getRegisterCount(const std::string& dataType) {
    if (dataType == "uint16" || dataType == "int16") {
        return 1;
    } else if (dataType == "uint32" || dataType == "int32" || dataType == "float32" || dataType == "fixed16_16") {
        return 2;
    }
    return 1;
}

// 辅助函数：解析寄存器值 - 返回uint32作为通用载体
uint32_t parseRegisterValue(const uint16_t* regs, const std::string& dataType, const std::string& byteOrder) {
    if (dataType == "uint16") {
        return regs[0];
    }
    else if (dataType == "int16") {
        return static_cast<uint16_t>(regs[0]);  // 保持位模式
    }
    else if (dataType == "uint32" || dataType == "int32" || dataType == "float32") {
        uint32_t value;
        if (byteOrder == "BA") {
            value = (static_cast<uint32_t>(regs[1]) << 16) | regs[0];
        } else {  // AB (默认)
            value = (static_cast<uint32_t>(regs[0]) << 16) | regs[1];
        }
        return value;
    }
    return 0;
}

// 辅助函数：解析 Q16.16 固定点数格式
// 格式：[符号位1][整数15位][小数16位]
// 算法：value / 65536，最高位为符号位
float parseFixed16_16(const uint16_t* regs, const std::string& byteOrder) {
    // 组合32位数据
    uint32_t rawValue;
    if (byteOrder == "BA") {
        rawValue = (static_cast<uint32_t>(regs[1]) << 16) | regs[0];
    } else {  // AB (默认大端序)
        rawValue = (static_cast<uint32_t>(regs[0]) << 16) | regs[1];
    }
    
    // 检查符号位（最高位bit31）
    bool isNegative = (rawValue & 0x80000000) != 0;
    
    // 清除符号位，保留数值部分（31位）
    if (isNegative) {
        rawValue = rawValue & 0x7FFFFFFF;
    }
    
    // 算法2：直接除以65536
    // 例如：0x0007ADA7 = 503207 → 503207/65536 = 7.678
    float result = static_cast<float>(rawValue) / 65536.0f;
    
    return isNegative ? -result : result;
}

// 辅助函数：限制到short范围
short clampToShort(float value) {
    if (value > 32767.0f) return 32767;
    if (value < -32768.0f) return -32768;
    return static_cast<short>(value);
}

// ================== Modbus RTU over TCP（原始传输） ==================
// 帧格式与标准 Modbus-RTU 完全一致（地址 + 功能码 + 数据 + CRC16），
// 仅物理介质换成 TCP socket，适用于串口服务器（网口→串口透传）或原生 RTU-over-TCP 设备。

// 标准 Modbus CRC16（多项式 0xA001，初始 0xFFFF），返回低字节在前
static uint16_t rtuCrc16(const uint8_t* data, size_t len) {
    uint16_t crc = 0xFFFF;
    for (size_t i = 0; i < len; ++i) {
        crc ^= data[i];
        for (int b = 0; b < 8; ++b) {
            if (crc & 0x0001) crc = (crc >> 1) ^ 0xA001;
            else crc >>= 1;
        }
    }
    return crc;
}

static int rtuTcpSendAll(SOCKET sock, const uint8_t* data, size_t len) {
    DWORD tv = 1000;
    setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, (const char*)&tv, sizeof(tv));
    size_t sent = 0;
    while (sent < len) {
        int n = send(sock, (const char*)(data + sent), (int)(len - sent), 0);
        if (n == SOCKET_ERROR) return -1;
        sent += n;
    }
    return 0;
}

static int rtuTcpRecvExact(SOCKET sock, uint8_t* buf, size_t len, int timeoutMs) {
    if (timeoutMs <= 0) timeoutMs = 100;
    DWORD tv = (DWORD)timeoutMs;
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, (const char*)&tv, sizeof(tv));
    size_t got = 0;
    while (got < len) {
        int n = recv(sock, (char*)(buf + got), (int)(len - got), 0);
        if (n <= 0) return -1;   // 超时 / 对端关闭 / 出错
        got += n;
    }
    return 0;
}

// 建立到串口服务器/设备的 TCP 连接（带连接超时）
static SOCKET rtuTcpConnect(const std::string& ip, int port, int timeoutMs) {
    SOCKET sock = socket(AF_INET, SOCK_STREAM, 0);
    if (sock == INVALID_SOCKET) return INVALID_SOCKET;

    // 非阻塞 connect + select 实现连接超时
    u_long mode = 1;
    ioctlsocket(sock, FIONBIO, &mode);

    sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons((u_short)port);
    if (InetPtonA(AF_INET, ip.c_str(), &addr.sin_addr) != 1) {
        closesocket(sock);
        return INVALID_SOCKET;
    }

    int rc = connect(sock, (sockaddr*)&addr, sizeof(addr));
    if (rc == SOCKET_ERROR) {
        int err = WSAGetLastError();
        if (err != WSAEWOULDBLOCK && err != WSAEINPROGRESS) {
            closesocket(sock);
            return INVALID_SOCKET;
        }
        fd_set wfds;
        FD_ZERO(&wfds);
        FD_SET(sock, &wfds);
        timeval tv;
        int t = (timeoutMs > 0) ? timeoutMs : 3000;
        tv.tv_sec = (long)(t / 1000);
        tv.tv_usec = (long)((t % 1000) * 1000);
        int sel = select(0, nullptr, &wfds, nullptr, &tv);
        if (sel <= 0) {
            closesocket(sock);
            return INVALID_SOCKET;
        }
        int soerr = 0;
        int soerrLen = sizeof(soerr);
        getsockopt(sock, SOL_SOCKET, SO_ERROR, (char*)&soerr, &soerrLen);
        if (soerr != 0) {
            closesocket(sock);
            return INVALID_SOCKET;
        }
    }
    // 恢复阻塞模式（后续用 SO_RCVTIMEO/SO_SNDTIMEO 控制超时）
    mode = 0;
    ioctlsocket(sock, FIONBIO, &mode);
    // 请求-应答小帧场景关闭 Nagle，降低交互延迟
    int nodelay = 1;
    setsockopt(sock, IPPROTO_TCP, TCP_NODELAY, (const char*)&nodelay, sizeof(nodelay));
    return sock;
}

// 通用事务：发送 RTU 请求，读取并按功能码解析应答，校验 CRC
// 成功返回应答数据区字节数（func 1/2/3/4 为数据区，5/6 为 4 字节回显）；失败返回 -1
static int rtuTcpTransact(SOCKET sock, uint8_t slave, uint8_t expectFunc,
                          const uint8_t* req, size_t reqLen,
                          uint8_t* respData, size_t maxRespData, int timeoutMs) {
    // 丢弃上次超时事务残留的应答字节，避免帧错位（连接级互斥保证此时无并发事务）
    u_long pending = 0;
    if (ioctlsocket(sock, FIONREAD, &pending) == 0 && pending > 0) {
        uint8_t discard[256];
        while (pending > 0) {
            size_t want = (pending < sizeof(discard)) ? (size_t)pending : sizeof(discard);
            int n = recv(sock, (char*)discard, (int)want, 0);
            if (n <= 0) break;
            pending -= (u_long)n;
        }
    }

    if (rtuTcpSendAll(sock, req, reqLen) != 0) return -1;

    // 应答头: [slave][func]
    uint8_t header[2];
    if (rtuTcpRecvExact(sock, header, 2, timeoutMs) != 0) return -1;
    if (header[0] != slave) return -1;

    uint8_t func = header[1];
    if (func & 0x80) {
        // 异常应答: [slave][func|0x80][exception][crc2]
        uint8_t tail[3];
        if (rtuTcpRecvExact(sock, tail, 3, timeoutMs) != 0) return -1;
        return -1;
    }
    if (func != expectFunc) return -1;

    size_t dataLen = 0;
    uint8_t byteCount = 0;
    switch (func) {
        case 0x01: case 0x02: case 0x03: case 0x04: {
            // [slave][func][byteCount][data...][crc2]
            if (rtuTcpRecvExact(sock, &byteCount, 1, timeoutMs) != 0) return -1;
            dataLen = byteCount;
            if (dataLen > maxRespData) return -1;
            break;
        }
        case 0x05: case 0x06: {
            // 写单线圈/单寄存器: 应答回显 [addrHi][addrLo][valHi][valLo] (不含头尾共4字节数据)
            dataLen = 4;
            break;
        }
        default:
            return -1;
    }

    uint8_t data[250];
    if (dataLen > 0) {
        if (rtuTcpRecvExact(sock, data, dataLen, timeoutMs) != 0) return -1;
    }
    uint8_t crcBytes[2];
    if (rtuTcpRecvExact(sock, crcBytes, 2, timeoutMs) != 0) return -1;

    // 校验 CRC（覆盖整个帧除最后 2 字节）
    uint8_t frame[256];
    size_t n = 0;
    frame[n++] = header[0];
    frame[n++] = header[1];
    if (func >= 0x01 && func <= 0x04) frame[n++] = byteCount;
    if (dataLen > 0) { memcpy(frame + n, data, dataLen); n += dataLen; }
    uint16_t calc = rtuCrc16(frame, n);
    if ((uint8_t)(calc & 0xFF) != crcBytes[0] || (uint8_t)(calc >> 8) != crcBytes[1]) return -1;

    if (func == 0x05 || func == 0x06) {
        // 写操作：校验应答回显与请求数据一致
        if (reqLen != 8) return -1;
        if (memcmp(data, req + 2, 4) != 0) return -1;
    }

    if (respData && dataLen > 0) memcpy(respData, data, dataLen);
    return (int)dataLen;
}

// 读位(1/2) / 寄存器(3/4)
static int rtuTcpReadData(SOCKET sock, uint8_t slave, uint8_t func, int addr, int count,
                          uint8_t* dest, size_t destBytes, int timeoutMs) {
    uint8_t req[8];
    req[0] = slave;
    req[1] = func;
    req[2] = (uint8_t)(addr >> 8);
    req[3] = (uint8_t)(addr & 0xFF);
    req[4] = (uint8_t)(count >> 8);
    req[5] = (uint8_t)(count & 0xFF);
    uint16_t crc = rtuCrc16(req, 6);
    req[6] = (uint8_t)(crc & 0xFF);
    req[7] = (uint8_t)(crc >> 8);

    uint8_t resp[250];
    int n = rtuTcpTransact(sock, slave, func, req, 8, resp, sizeof(resp), timeoutMs);
    if (n < 0) return -1;
    if ((size_t)n != destBytes) return -1;
    if (n > 0) memcpy(dest, resp, n);
    return count;
}

static int rtuTcpReadBits(SOCKET sock, uint8_t slave, uint8_t func, int addr, int count, uint8_t* dest, int timeoutMs) {
    if (count <= 0 || count > 2000) return -1;
    // 应答为打包位，需解包为"每通道一字节"，与 modbus_read_bits 语义一致
    uint8_t packed[250];
    size_t packedBytes = (size_t)((count + 7) / 8);
    if (rtuTcpReadData(sock, slave, func, addr, count, packed, packedBytes, timeoutMs) == -1) return -1;
    for (int i = 0; i < count; ++i) {
        dest[i] = (packed[i / 8] >> (i % 8)) & 0x01;
    }
    return count;
}

static int rtuTcpReadRegisters(SOCKET sock, uint8_t slave, uint8_t func, int addr, int count, uint16_t* dest, int timeoutMs) {
    if (count <= 0 || count > 125) return -1;
    // 应答为大端字节流，逐寄存器转为主机序，与 modbus_read_registers 语义一致
    uint8_t raw[250];
    if (rtuTcpReadData(sock, slave, func, addr, count, raw, (size_t)count * 2, timeoutMs) == -1) return -1;
    for (int i = 0; i < count; ++i) {
        dest[i] = (uint16_t)((raw[2 * i] << 8) | raw[2 * i + 1]);
    }
    return count;
}

// 写单线圈(5) / 写单寄存器(6)
static int rtuTcpWriteSingle(SOCKET sock, uint8_t slave, uint8_t func, int addr, int value, int timeoutMs) {
    uint8_t req[8];
    req[0] = slave;
    req[1] = func;
    req[2] = (uint8_t)(addr >> 8);
    req[3] = (uint8_t)(addr & 0xFF);
    if (func == 0x05) {
        req[4] = value ? 0xFF : 0x00;
        req[5] = 0x00;
    } else {
        req[4] = (uint8_t)(value >> 8);
        req[5] = (uint8_t)(value & 0xFF);
    }
    uint16_t crc = rtuCrc16(req, 6);
    req[6] = (uint8_t)(crc & 0xFF);
    req[7] = (uint8_t)(crc >> 8);

    uint8_t resp[8];
    int n = rtuTcpTransact(sock, slave, func, req, 8, resp, sizeof(resp), timeoutMs);
    return (n < 0) ? -1 : 1;
}

// 辅助函数：尝试重连设备
bool attemptReconnect(uint8 deviceIndex) {
    if (!g_deviceConnectionKey.count(deviceIndex)) return false;
    
    auto connectionKey = g_deviceConnectionKey[deviceIndex];
    auto& _args = g_args[deviceIndex];
    
    // 检查是否到了重连时间
    auto now = std::chrono::steady_clock::now();
    if (g_lastReconnectAttempt.count(deviceIndex)) {
        auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
            now - g_lastReconnectAttempt[deviceIndex]).count();
        if (elapsed < RECONNECT_INTERVAL_MS) {
            return false;  // 还没到重连时间
        }
    }
    
    g_lastReconnectAttempt[deviceIndex] = now;
    g_connectionStates[deviceIndex] = ConnectionState::Reconnecting;
    
    // 获取连接上下文
    auto itCtx = g_ctxs.find(deviceIndex);
    if (itCtx == g_ctxs.end()) return false;
    modbus_t* ctx = itCtx->second;
    
    // 尝试重新连接
    std::lock_guard<std::mutex> lock(g_connectionMutexes[connectionKey]);
    
    // RTU-over-TCP：关闭旧 socket 并重新建立 TCP 连接
    if (g_driverTypes[deviceIndex] == MODBUS_DRIVER_RTU_TCP) {
        if (g_rtuTcpConnections.count(connectionKey)) {
            auto& conn = g_rtuTcpConnections[connectionKey];
            if (conn.sock != INVALID_SOCKET) {
                closesocket(conn.sock);
                conn.sock = INVALID_SOCKET;
            }
            conn.sock = rtuTcpConnect(conn.ip, conn.port, conn.timeoutMs > 0 ? conn.timeoutMs : 3000);
            if (conn.sock != INVALID_SOCKET) {
                g_connectionStates[deviceIndex] = ConnectionState::Connected;
                g_consecutiveFailures[deviceIndex] = 0;
                return true;
            }
        }
        g_connectionStates[deviceIndex] = ConnectionState::Disconnected;
        return false;
    }
    
    // 先关闭旧连接
    modbus_close(ctx);
    
    // 尝试重连
    if (modbus_connect(ctx) != -1) {
        // 重连成功
        g_connectionStates[deviceIndex] = ConnectionState::Connected;
        g_consecutiveFailures[deviceIndex] = 0;
        
        // 重新设置超时
        modbus_set_response_timeout(ctx, _args.TimeoutMs / 1000, (_args.TimeoutMs % 1000) * 1000);
        
        return true;
    }
    
    // 重连失败
    g_connectionStates[deviceIndex] = ConnectionState::Disconnected;
    return false;
}

// 辅助函数：读取DI数据
int queryModbusDI(uint8 deviceIndex) {
    auto itCtx = g_ctxs.find(deviceIndex);
    if (itCtx == g_ctxs.end()) return 0;
    modbus_t* ctx = itCtx->second;

    auto& _args = g_args[deviceIndex];
    auto connectionKey = g_deviceConnectionKey[deviceIndex];

    std::lock_guard<std::mutex> lock(g_connectionMutexes[connectionKey]);

    if (_args.DIReadAddr < 0 || _args.DIReadCount <= 0) return 0;

    auto _readData = g_readDIData[deviceIndex];
    int _readCount = -1;
    
    if (g_driverTypes[deviceIndex] == MODBUS_DRIVER_RTU_TCP) {
        // RTU-over-TCP：原始 RTU 帧
        SOCKET sock = g_rtuTcpConnections[connectionKey].sock;
        if (sock == INVALID_SOCKET) return -1;
        // 缓冲区上限保护（g_readDIData 为 InputCount 字节，解包后每位一字节）
        int diCount = _args.DIReadCount;
        if (diCount > devInfo.InputCount) diCount = devInfo.InputCount;
        if (_args.DIFuncCode == 0x01) {
            _readCount = rtuTcpReadBits(sock, (uint8_t)_args.SlaveAddr, 0x01, _args.DIReadAddr, diCount, _readData, _args.TimeoutMs);
        } else if (_args.DIFuncCode == 0x02) {
            _readCount = rtuTcpReadBits(sock, (uint8_t)_args.SlaveAddr, 0x02, _args.DIReadAddr, diCount, _readData, _args.TimeoutMs);
        }
    }
    else {
        if (modbus_set_slave(ctx, _args.SlaveAddr) == -1) {
            return -1;
        }
        if (_args.DIFuncCode == 0x01) {
            _readCount = modbus_read_bits(ctx, _args.DIReadAddr, _args.DIReadCount, _readData);
        } else if (_args.DIFuncCode == 0x02) {
            _readCount = modbus_read_input_bits(ctx, _args.DIReadAddr, _args.DIReadCount, _readData);
        }
    }
    
    if (_readCount == -1) return -1;
    
    // 线程安全地更新读取计数
    {
        std::lock_guard<std::mutex> dataLock(g_dataMutexes[deviceIndex]);
        g_diReadCount[deviceIndex] = _readCount;
    }
    return _readCount;
}

// 辅助函数：读取AI数据（支持单通道和多通道模式）
int queryModbusAI(uint8 deviceIndex) {
    auto itCtx = g_ctxs.find(deviceIndex);
    if (itCtx == g_ctxs.end()) return 0;
    modbus_t* ctx = itCtx->second;

    auto& _args = g_args[deviceIndex];
    auto connectionKey = g_deviceConnectionKey[deviceIndex];

    std::lock_guard<std::mutex> lock(g_connectionMutexes[connectionKey]);

    // 统一的多通道模式
    if (_args.channelConfigs.empty()) return 0;

    bool useRtuTcp = (g_driverTypes[deviceIndex] == MODBUS_DRIVER_RTU_TCP);
    SOCKET sock = INVALID_SOCKET;
    if (useRtuTcp) {
        sock = g_rtuTcpConnections[connectionKey].sock;
        if (sock == INVALID_SOCKET) return -1;
    }
    else {
        if (modbus_set_slave(ctx, _args.SlaveAddr) == -1) {
            return -1;
        }
    }
    
    int totalRead = 0;
    for (const auto& pair : _args.channelConfigs) {
        int channelIndex = pair.first;
        const ChannelConfig& config = pair.second;
        
        int regCount = getRegisterCount(config.dataType);
        uint16_t* channelBuffer = g_readAIData[deviceIndex] + channelIndex * 2;  // 每个通道最多2个寄存器
        int _readCount = -1;
        
        if (useRtuTcp) {
            // RTU-over-TCP：原始 RTU 帧
            if (config.funcCode == 0x03) {
                _readCount = rtuTcpReadRegisters(sock, (uint8_t)_args.SlaveAddr, 0x03, config.address, regCount, channelBuffer, _args.TimeoutMs);
            } else if (config.funcCode == 0x04) {
                _readCount = rtuTcpReadRegisters(sock, (uint8_t)_args.SlaveAddr, 0x04, config.address, regCount, channelBuffer, _args.TimeoutMs);
            }
        }
        else {
            if (config.funcCode == 0x03) {
                _readCount = modbus_read_registers(ctx, config.address, regCount, channelBuffer);
            } else if (config.funcCode == 0x04) {
                _readCount = modbus_read_input_registers(ctx, config.address, regCount, channelBuffer);
            }
        }
        
        if (_readCount != -1) {
            totalRead += _readCount;
        }
        
        // 通道之间添加命令间隔，避免设备响应不过来
        std::this_thread::sleep_for(std::chrono::milliseconds(_args.CommandIntervalMs));
    }
    
    // 线程安全地更新读取计数
    {
        std::lock_guard<std::mutex> dataLock(g_dataMutexes[deviceIndex]);
        g_aiReadCount[deviceIndex] = totalRead;
    }
    return totalRead;
}

void queryModbusRegistersThread(uint8 deviceIndex) {
    auto connectionKey = g_deviceConnectionKey[deviceIndex];

    // 读线程 - 纯主动轮询模式，支持断线重连
    std::thread _readThread([deviceIndex, connectionKey]() {
        while (!g_stopFlags[deviceIndex].load()) {
            auto& _args = g_args[deviceIndex]; // 从全局获取，避免悬空引用
            
            // 如果处于断线状态，尝试重连
            if (g_connectionStates[deviceIndex] == ConnectionState::Disconnected) {
                if (attemptReconnect(deviceIndex)) {
                    // 重连成功，继续正常读取
                } else {
                    // 重连失败，等待后再试
                    std::this_thread::sleep_for(std::chrono::milliseconds(1000));
                    continue;
                }
            }
            
            bool hasAnySuccess = false;
            bool hasAnyAttempt = false;
            
            // 读取DI数据
            if (_args.DIReadCount > 0) {
                hasAnyAttempt = true;
                int ret = queryModbusDI(deviceIndex);
                if (ret != -1) {
                    hasAnySuccess = true;
                }
                
                // 如果还有AI要读，添加命令间隔
                if (!_args.channelConfigs.empty()) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(_args.CommandIntervalMs));
                }
            }

            // 读取AI数据
            if (!_args.channelConfigs.empty()) {
                hasAnyAttempt = true;
                int ret = queryModbusAI(deviceIndex);
                if (ret != -1) {
                    hasAnySuccess = true;
                }
            }
            
            // 断线检测逻辑（改进：只有尝试了但全部失败才计数）
            // 如果 MaxConsecutiveFailures 为 0，禁用断线检测和重连功能
            if (_args.MaxConsecutiveFailures > 0) {
                if (hasAnyAttempt && !hasAnySuccess) {
                    // 全部失败，增加失败计数
                    g_consecutiveFailures[deviceIndex]++;
                    if (g_consecutiveFailures[deviceIndex] >= _args.MaxConsecutiveFailures) {
                        // 判定为断线
                        g_connectionStates[deviceIndex] = ConnectionState::Disconnected;
                        // 清空读取计数，避免应用层拿到旧数据
                        {
                            std::lock_guard<std::mutex> dataLock(g_dataMutexes[deviceIndex]);
                            g_diReadCount[deviceIndex] = -1;
                            g_aiReadCount[deviceIndex] = -1;
                        }
                        // 下一轮循环会尝试重连，这里先快速等待
                        std::this_thread::sleep_for(std::chrono::milliseconds(RECONNECT_FAST_RETRY_MS));
                        continue;
                    }
                } else if (hasAnySuccess) {
                    // 只要有任意一次成功，就重置失败计数
                    g_consecutiveFailures[deviceIndex] = 0;
                    if (g_connectionStates[deviceIndex] != ConnectionState::Connected) {
                        g_connectionStates[deviceIndex] = ConnectionState::Connected;
                    }
                }
            }
            
            // 一轮读取完成后，等待轮询间隔
            std::this_thread::sleep_for(std::chrono::milliseconds(_args.PollIntervalMs));
        }
    });

    // 写线程 - 支持断线处理
    std::thread _writeThread([deviceIndex, connectionKey]() {
        while (!g_stopFlags[deviceIndex].load())
        {
            auto& _args = g_args[deviceIndex]; // 从全局获取，避免悬空引用
            
            // 如果设备断线，清空写队列，避免积压
            if (g_connectionStates[deviceIndex] == ConnectionState::Disconnected) {
                {
                    std::lock_guard<std::mutex> lock(g_queueMutexes[deviceIndex]);
                    while (!g_writeQueues[deviceIndex].empty()) {
                        g_writeQueues[deviceIndex].pop();  // 丢弃写任务
                    }
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(1000));
                continue;
            }
            
            std::unique_lock<std::mutex> lock(g_queueMutexes[deviceIndex]);
            g_writeQueueConditions[deviceIndex].wait_for(lock, std::chrono::milliseconds(100), [deviceIndex] {
                return !g_writeQueues[deviceIndex].empty() || g_stopFlags[deviceIndex].load();
                });

            if (g_stopFlags[deviceIndex].load()) break;

            auto& _writeQueue = g_writeQueues[deviceIndex];
            if (_writeQueue.empty()) continue;

            auto ctx = g_ctxs[deviceIndex];

            // 取出所有写任务
            std::vector<WriteTask> tasks;
            while (!_writeQueue.empty()) {
                tasks.push_back(_writeQueue.front());
                _writeQueue.pop();
            }
            lock.unlock();

            std::lock_guard<std::mutex> lockConn(g_connectionMutexes[connectionKey]);
            bool useRtuTcp = (g_driverTypes[deviceIndex] == MODBUS_DRIVER_RTU_TCP);
            SOCKET sock = INVALID_SOCKET;
            if (useRtuTcp) {
                sock = g_rtuTcpConnections[connectionKey].sock;
                if (sock == INVALID_SOCKET) continue;
            }
            else {
                if (modbus_set_slave(ctx, _args.SlaveAddr) == -1) {
                    continue;
                }
            }

            for (const auto& task : tasks) {
                // 如果设备断线，停止写入
                if (g_connectionStates[deviceIndex] == ConnectionState::Disconnected) {
                    break;
                }
                
                int ret = -1;
                if (useRtuTcp) {
                    // RTU-over-TCP：原始 RTU 帧
                    if (task.writeType == 5) {
                        ret = rtuTcpWriteSingle(sock, (uint8_t)_args.SlaveAddr, 0x05, task.writeAddr, task.writeData == 0 ? 0 : 1, _args.TimeoutMs);
                    }
                    else if (task.writeType == 6) {
                        ret = rtuTcpWriteSingle(sock, (uint8_t)_args.SlaveAddr, 0x06, task.writeAddr, task.writeData, _args.TimeoutMs);
                    }
                }
                else if (task.writeType == 5) {
                    int _bitValue = task.writeData == 0 ? 0 : 1;
                    // 修复：task.writeAddr 已经包含偏移，不需要再次添加
                    // 降低重试次数，减少断线时的阻塞时间
                    ret = execModbusWithRetry([&]() {
                        return modbus_write_bit(ctx, task.writeAddr, _bitValue);
                        }, MAX_WRITE_RETRIES, _args.RetryWaitMs);
                }
                else if (task.writeType == 6) {
                    ret = execModbusWithRetry([&]() {
                        return modbus_write_register(ctx, task.writeAddr, task.writeData);
                        }, MAX_WRITE_RETRIES, _args.RetryWaitMs);
                }
                
                // 如果写入失败，增加失败计数（仅在启用断线检测时）
                if (_args.MaxConsecutiveFailures > 0) {
                    if (ret == -1) {
                        g_consecutiveFailures[deviceIndex]++;
                        if (g_consecutiveFailures[deviceIndex] >= _args.MaxConsecutiveFailures) {
                            // 判定为断线
                            g_connectionStates[deviceIndex] = ConnectionState::Disconnected;
                            break;  // 停止处理剩余写任务
                        }
                    } else {
                        // 写入成功，重置失败计数
                        g_consecutiveFailures[deviceIndex] = 0;
                    }
                }
                
                std::this_thread::sleep_for(std::chrono::milliseconds(_args.RetryWaitMs));
            }
        }
    });
    
    _readThread.join();
    _writeThread.join();
}

IOUI_API int IOUI_CALL SetPluginRuntimeRoot(const char *runtimeRoot)
{
    if (!runtimeRoot || runtimeRoot[0] == '\0')
    {
        return 0;
    }
    DevelopHelper::Paths::Instance().SetRuntimeRoot(runtimeRoot);
    return 1;
}
IOUI_API int __stdcall OpenDevice(uint8 deviceIndex)
{
    std::string path = DevelopHelper::Paths::Instance().GetModuleDir();
    std::string config_file_path = path + "Config\\MODBUS\\config.ini";
    if (!g_iniFile) g_iniFile = std::make_shared<mINI::INIFile>(config_file_path);
    if (!g_iniStructure) g_iniStructure = std::make_shared<mINI::INIStructure>();
    g_iniFile->read(*g_iniStructure);
    auto& ini = *g_iniStructure;

    // 加载表达式配置（只加载一次）
    static bool expressionsLoaded = false;
    if (!expressionsLoaded && ini.has("expressions")) {
        std::map<std::string, std::string> exprs;
        for (const auto& kv : ini["expressions"]) {
            exprs[kv.first] = kv.second;
        }
        g_exprParser.loadExpressions(exprs);
        expressionsLoaded = true;
    }

    const auto& deviceSection = BuildDeviceAttribute("device", deviceIndex);
    auto& defaultSection = ini["default"];

    std::map<std::string, std::string> defaultConfig;
    for (auto& kv : defaultSection) defaultConfig[kv.first] = kv.second;
    auto& deviceSectionMap = ini[deviceSection];
    for (auto& kv : deviceSectionMap) defaultConfig[kv.first] = kv.second;

    std::string _modbusDriver = "modbus_rtu";
    std::string _port = "1";
    std::string _ip = "127.0.0.1";
    int _slaveAddr = 1;
    int _baudRate = 9600;
    int _dataBit = 8;
    int _stopBit = 1;
    std::string _parity = "N";
    int _tcpPort = 502;

    if (defaultConfig.count("driver")) _modbusDriver = defaultConfig["driver"];
    if (defaultConfig.count("port")) _port = defaultConfig["port"];
    if (defaultConfig.count("ip")) _ip = defaultConfig["ip"];
    if (defaultConfig.count("slave_addr")) _slaveAddr = std::stoi(defaultConfig["slave_addr"], nullptr, 0);
    if (defaultConfig.count("baud_rate")) _baudRate = std::stoi(defaultConfig["baud_rate"]);
    if (defaultConfig.count("data_bit")) _dataBit = std::stoi(defaultConfig["data_bit"]);
    if (defaultConfig.count("stop_bit")) _stopBit = std::stoi(defaultConfig["stop_bit"]);
    if (defaultConfig.count("parity")) _parity = defaultConfig["parity"];
    // 端口安全解析：非数字/越界时保持默认值，避免 std::stoi 抛异常导致 OpenDevice 崩溃
    auto parsePortSafe = [](const std::string& s, int defVal) -> int {
        char* end = nullptr;
        long v = strtol(s.c_str(), &end, 0);
        return (end != s.c_str() && v >= 1 && v <= 65535) ? (int)v : defVal;
    };
    if (defaultConfig.count("tcp_port")) _tcpPort = parsePortSafe(defaultConfig["tcp_port"], _tcpPort);
    // 通用性：未显式指定 tcp_port 时，对基于 TCP 的驱动（modbus_tcp / modbus_rtu_tcp）
    // 兼容沿用 port= 作为 TCP 端口，保证两种 TCP 驱动配置写法一致
    if (!defaultConfig.count("tcp_port") && _modbusDriver != "modbus_rtu" && defaultConfig.count("port")) {
        _tcpPort = parsePortSafe(defaultConfig["port"], _tcpPort);
    }

    std::string connectionKey;
    int driverType = MODBUS_DRIVER_RTU;
    if (_modbusDriver == "modbus_rtu") connectionKey = "rtu_" + _port;
    else if (_modbusDriver == "modbus_tcp") { connectionKey = "tcp_" + _ip + ":" + std::to_string(_tcpPort); driverType = MODBUS_DRIVER_TCP; }
    else if (_modbusDriver == "modbus_rtu_tcp") { connectionKey = "rtu_tcp_" + _ip + ":" + std::to_string(_tcpPort); driverType = MODBUS_DRIVER_RTU_TCP; }
    else return 0;

    modbus_t* ctx = nullptr;
    {
        std::lock_guard<std::mutex> lock(connectionMutex);
        if (driverType == MODBUS_DRIVER_RTU_TCP) {
            // 共享的 RTU-over-TCP 原始 socket 连接
            if (g_rtuTcpConnections.count(connectionKey)) {
                g_rtuTcpRefCount[connectionKey]++;
            }
            else {
                int connectTimeoutMs = 100;
                if (defaultConfig.count("timeout_ms")) {
                    connectTimeoutMs = std::stoi(defaultConfig["timeout_ms"]);
                    if (connectTimeoutMs <= 0) connectTimeoutMs = 100;
                }
                RtuTcpConnection conn;
                conn.ip = _ip;
                conn.port = _tcpPort;
                conn.timeoutMs = connectTimeoutMs;
                conn.sock = rtuTcpConnect(_ip, _tcpPort, connectTimeoutMs);
                if (conn.sock == INVALID_SOCKET) return 0;

                g_rtuTcpConnections[connectionKey] = conn;
                g_rtuTcpRefCount[connectionKey] = 1;
                // 共享连接互斥锁（与 libmodbus 连接共用同一套锁）
                g_connectionMutexes[connectionKey];
            }
        }
        else if (g_connectionMap.count(connectionKey)) {
            ctx = g_connectionMap[connectionKey];
            g_connectionRefCount[connectionKey]++;
        }
        else {
            if (_modbusDriver == "modbus_rtu") {
                std::string serialName = "\\\\.\\COM" + _port;
                ctx = modbus_new_rtu(serialName.c_str(), _baudRate, _parity[0], _dataBit, _stopBit);
            }
            else if (_modbusDriver == "modbus_tcp") {
                ctx = modbus_new_tcp(_ip.c_str(), _tcpPort);
            }
            if (ctx == nullptr) return 0;
            if (modbus_connect(ctx) == -1) {
                modbus_free(ctx);
                return 0;
            }

            g_connectionMap[connectionKey] = ctx;
            g_connectionRefCount[connectionKey] = 1;

            // 新增共享连接互斥锁
            g_connectionMutexes[connectionKey];
        }
    }

    g_deviceConnectionKey[deviceIndex] = connectionKey;
    g_driverTypes[deviceIndex] = driverType;
    // RTU-over-TCP 设备无真实 modbus 上下文；置空指针仅用于存在性检查
    g_ctxs[deviceIndex] = ctx;

    if (!g_args.count(deviceIndex)) {
        g_args[deviceIndex] = ModbusArgs();
        
        // 每个通道最多需要2个寄存器，确保缓冲区足够大
        // 使用 devInfo.InputCount 作为最大通道数限制
        int bufferSize = devInfo.InputCount * 2;
        uint16_t* aiData = new uint16_t[bufferSize];
        std::fill(aiData, aiData + bufferSize, 0);
        g_readAIData[deviceIndex] = aiData;

        uint8_t* diData = new uint8_t[devInfo.InputCount];
        g_readDIData[deviceIndex] = diData;

        g_diReadCount[deviceIndex] = 0;
        g_aiReadCount[deviceIndex] = 0;

        lastDOStatusMap[deviceIndex] = std::vector<short>(devInfo.OutputCount, 0);
        
        // 初始化数据互斥锁
        g_dataMutexes[deviceIndex];
    }

    auto& _args = g_args[deviceIndex];
    _args.SlaveAddr = _slaveAddr;
    _args.DIFuncCode = defaultConfig.count("di_func") ? std::stoi(defaultConfig["di_func"], nullptr, 0) : 0x02;
    _args.DIReadAddr = defaultConfig.count("di_addr") ? std::stoi(defaultConfig["di_addr"], nullptr, 0) : 0x0000;
    _args.DIReadCount = defaultConfig.count("di_num") ? std::stoi(defaultConfig["di_num"], nullptr, 0) : 0x0000;
    
    int defaultAIFuncCode = defaultConfig.count("ai_func") ? std::stoi(defaultConfig["ai_func"], nullptr, 0) : 0x04;
    _args.AIFuncCode = defaultAIFuncCode;
    
    // 读取AI通道配置（统一格式）
    _args.channelConfigs.clear();
    
    // 优先检查 ai_channel（默认通道0配置）
    if (defaultConfig.count("ai_channel")) {
        ChannelConfig config = parseChannelConfig(defaultConfig["ai_channel"], defaultAIFuncCode);
        _args.channelConfigs[0] = config;
    }
    
    // 检查 ai_channel_N 通道映射配置
    for (const auto& kv : defaultConfig) {
        if (kv.first.find("ai_channel_") == 0) {
            int channelIndex = std::stoi(kv.first.substr(11));  // "ai_channel_".length() = 11
            ChannelConfig config = parseChannelConfig(kv.second, defaultAIFuncCode);
            _args.channelConfigs[channelIndex] = config;  // 会覆盖 ai_channel 的配置
        }
    }

    // 读取超时和重试等待配置
    if (defaultConfig.count("timeout_ms"))
        _args.TimeoutMs = std::stoi(defaultConfig["timeout_ms"]);
    if (defaultConfig.count("retry_wait_ms"))
        _args.RetryWaitMs = std::stoi(defaultConfig["retry_wait_ms"]);

    // 读取轮询间隔和命令间隔配置
    if (defaultConfig.count("poll_interval_ms"))
        _args.PollIntervalMs = std::stoi(defaultConfig["poll_interval_ms"]);
    if (defaultConfig.count("command_interval_ms"))
        _args.CommandIntervalMs = std::stoi(defaultConfig["command_interval_ms"]);

    // 读取DO写操作起始地址配置
    if (defaultConfig.count("do_addr"))
        _args.DoAddr = std::stoi(defaultConfig["do_addr"], nullptr, 0);
    else
        _args.DoAddr = 0;

    // 读取DO功能码配置（修复：添加第三个参数支持0x前缀）
    if (defaultConfig.count("do_func"))
        _args.DefaultDoFunc = std::stoi(defaultConfig["do_func"], nullptr, 0);
    else
        _args.DefaultDoFunc = 5;

    // 读取断线检测阈值配置
    if (defaultConfig.count("max_consecutive_failures"))
        _args.MaxConsecutiveFailures = std::stoi(defaultConfig["max_consecutive_failures"]);

    // 设置modbus超时（RTU-over-TCP 使用原始 socket 超时，无需设置 libmodbus 超时）
    if (driverType == MODBUS_DRIVER_RTU_TCP) {
        // 与共享连接的读/写/重连线程互斥，避免并发访问 timeoutMs
        std::lock_guard<std::mutex> lock(g_connectionMutexes[connectionKey]);
        if (g_rtuTcpConnections.count(connectionKey)) {
            g_rtuTcpConnections[connectionKey].timeoutMs = _args.TimeoutMs;
        }
    }
    else if (ctx != nullptr) {
        modbus_set_response_timeout(ctx, _args.TimeoutMs / 1000, (_args.TimeoutMs % 1000) * 1000);
    }

    // 初始化连接状态和断线检测
    g_connectionStates[deviceIndex] = ConnectionState::Connected;
    g_consecutiveFailures[deviceIndex] = 0;

    // 初始化线程退出标志并启动线程
    g_stopFlags[deviceIndex].store(false);
    g_threads[deviceIndex] = std::thread(queryModbusRegistersThread, deviceIndex);

    return 1;
}

IOUI_API int __stdcall CloseDevice(uint8 deviceIndex)
{
    modbus_t* ctx = nullptr;
    std::string connectionKey;

    {
        std::lock_guard<std::mutex> lock(connectionMutex);
        if (g_deviceConnectionKey.count(deviceIndex)) {
            connectionKey = g_deviceConnectionKey[deviceIndex];
            if (g_connectionMap.count(connectionKey)) {
                ctx = g_connectionMap[connectionKey];
            }
        }
    }

    if (connectionKey.empty()) return 0;

    bool useRtuTcp = (g_driverTypes[deviceIndex] == MODBUS_DRIVER_RTU_TCP);

    // 告诉线程停止运行
    g_stopFlags[deviceIndex].store(true);

    // 通知写线程以防阻塞
    g_writeQueueConditions[deviceIndex].notify_all();

    // 等待线程安全退出
    if (g_threads.count(deviceIndex) && g_threads[deviceIndex].joinable()) {
        g_threads[deviceIndex].join();
        g_threads.erase(deviceIndex);
    }
    g_stopFlags.erase(deviceIndex);

    {
        std::lock_guard<std::mutex> lock(connectionMutex);
        if (useRtuTcp) {
            // 释放共享的 RTU-over-TCP socket 连接
            if (g_rtuTcpRefCount.count(connectionKey)) {
                g_rtuTcpRefCount[connectionKey]--;
                if (g_rtuTcpRefCount[connectionKey] <= 0) {
                    if (g_rtuTcpConnections.count(connectionKey) &&
                        g_rtuTcpConnections[connectionKey].sock != INVALID_SOCKET) {
                        closesocket(g_rtuTcpConnections[connectionKey].sock);
                    }
                    g_rtuTcpConnections.erase(connectionKey);
                    g_rtuTcpRefCount.erase(connectionKey);
                    g_connectionMutexes.erase(connectionKey);
                }
            }
        }
        else if (g_connectionRefCount.count(connectionKey)) {
            g_connectionRefCount[connectionKey]--;
            if (g_connectionRefCount[connectionKey] <= 0) {
                modbus_close(ctx);
                modbus_free(ctx);
                g_connectionMap.erase(connectionKey);
                g_connectionRefCount.erase(connectionKey);
                g_connectionMutexes.erase(connectionKey);
            }
        }
        g_deviceConnectionKey.erase(deviceIndex);
        g_driverTypes.erase(deviceIndex);
    }

    delete[] g_readAIData[deviceIndex];
    delete[] g_readDIData[deviceIndex];

    g_readAIData.erase(deviceIndex);
    g_readDIData.erase(deviceIndex);
    g_diReadCount.erase(deviceIndex);
    g_aiReadCount.erase(deviceIndex);
    g_dataMutexes.erase(deviceIndex);
    lastDOStatusMap.erase(deviceIndex);

    // 清理连接状态和断线检测相关数据
    g_connectionStates.erase(deviceIndex);
    g_consecutiveFailures.erase(deviceIndex);
    g_lastReconnectAttempt.erase(deviceIndex);

    g_ctxs.erase(deviceIndex);
    g_args.erase(deviceIndex);

    return 1;
}


const BYTE funcChannel = 240;
const BYTE writeFuncChannel = 250;

IOUI_API int __stdcall SetDeviceDO(uint8 deviceIndex, short* InDOStatus)
{
    auto ctxIt = g_ctxs.find(deviceIndex);
    if (ctxIt == g_ctxs.end()) return 0;
    auto& _ctx = ctxIt->second;
    auto connectionKey = g_deviceConnectionKey[deviceIndex];

    static std::vector<short> changedChannel;
    changedChannel.clear();

    auto& lastDOStatus = lastDOStatusMap[deviceIndex];

    for (BYTE i = 0; i < devInfo.InputCount; i++) {
        if (i >= funcChannel && i <= 255) {
            continue;
        }
        if (InDOStatus[i] != lastDOStatus[i]) {
            changedChannel.push_back(i);
        }
    }
    std::copy(InDOStatus, InDOStatus + funcChannel, lastDOStatus.begin());

    bool hasDirtyValue = false;
    if (changedChannel.size() > 0) {
        auto& _args = g_args[deviceIndex];
        auto funcCode = InDOStatus[writeFuncChannel];
        funcCode = funcCode == 0 ? _args.DefaultDoFunc : funcCode;
        
        // 验证功能码合法性，只允许 5 (写线圈) 或 6 (写寄存器)
        if (funcCode != 5 && funcCode != 6) {
            funcCode = _args.DefaultDoFunc;  // 使用默认值
        }
        
        for (short i : changedChannel) {
            WriteTask task;
            task.writeType = funcCode;
            task.writeAddr = _args.DoAddr + i;
            task.writeData = InDOStatus[i];
            {
                std::lock_guard<std::mutex> lock(g_queueMutexes[deviceIndex]);
                g_writeQueues[deviceIndex].push(task);
            }
        }
        hasDirtyValue = true;
    }

    auto _funcCode = InDOStatus[funcChannel];
    if (_funcCode == 1 || _funcCode == 2) {
        WriteTask task;
        task.writeType = _funcCode == 1 ? 5 : 6;
        task.writeAddr = InDOStatus[funcChannel + 1];
        task.writeData = InDOStatus[funcChannel + 2];
        {
            std::lock_guard<std::mutex> lock(g_queueMutexes[deviceIndex]);
            g_writeQueues[deviceIndex].push(task);
        }
        hasDirtyValue = true;
    }
    // 如果 _funcCode 是其他值(0, 3+)，忽略此操作（防止无效写入）

    if (hasDirtyValue)
        g_writeQueueConditions[deviceIndex].notify_one();

    return 1;
}

IOUI_API int __stdcall GetDeviceDO(uint8 deviceIndex, short* OutDOStatus)
{
    std::fill_n(OutDOStatus + funcChannel, 9, 0);
    return 1;
}

IOUI_API int __stdcall GetDeviceDI(uint8 deviceIndex, BYTE* OutDIStatus)
{
    if (!g_ctxs.count(deviceIndex)) return 0;

    int _recvCount;
    {
        std::lock_guard<std::mutex> dataLock(g_dataMutexes[deviceIndex]);
        _recvCount = g_diReadCount[deviceIndex];
        if (_recvCount <= 0) return 0;
    }

    auto& _readData = g_readDIData[deviceIndex];

    for (uint8 _idx = 0; _idx < _recvCount; ++_idx) {
        auto _byteValue = _readData[_idx];
        OutDIStatus[_idx] = _byteValue;
        if (_idx >= devInfo.InputCount) break;
    }

    {
        std::lock_guard<std::mutex> dataLock(g_dataMutexes[deviceIndex]);
        g_diReadCount[deviceIndex] = -1;
    }
    return 1;
}

IOUI_API int __stdcall GetDeviceAD_INT(uint8 deviceIndex, int32_t* OutADStatus)
{
    auto _args = g_args[deviceIndex];
    
    int _recvCount;
    {
        std::lock_guard<std::mutex> dataLock(g_dataMutexes[deviceIndex]);
        _recvCount = g_aiReadCount[deviceIndex];
        if (_recvCount <= 0) return 0;
    }

    auto& tab_reg = g_readAIData[deviceIndex];

    // 统一的多通道模式
    if (_args.channelConfigs.empty()) return 0;
    
    // 遍历每个配置的通道
    for (const auto& pair : _args.channelConfigs) {
        int channelIndex = pair.first;
        const ChannelConfig& config = pair.second;
        
        // 边界检查：防止缓冲区溢出
        if (channelIndex >= devInfo.InputCount) {
            continue;
        }
        
        // 获取该通道的数据缓冲区
        uint16_t* channelBuffer = tab_reg + channelIndex * 2;
        
        // 根据数据类型解析原始值
        double rawValue;
        
        if (config.dataType == "fixed16_16") {
            // Q16.16 固定点数格式（特殊处理）
            rawValue = static_cast<double>(parseFixed16_16(channelBuffer, config.byteOrder));
        }
        else {
            // 其他数据类型使用通用解析
            uint32_t rawBits = parseRegisterValue(channelBuffer, config.dataType, config.byteOrder);
            
            if (config.dataType == "uint16") {
                rawValue = static_cast<double>(static_cast<uint16_t>(rawBits));
            }
            else if (config.dataType == "int16") {
                rawValue = static_cast<double>(static_cast<int16_t>(rawBits));
            }
            else if (config.dataType == "uint32") {
                rawValue = static_cast<double>(rawBits);
            }
            else if (config.dataType == "int32") {
                rawValue = static_cast<double>(static_cast<int32_t>(rawBits));
            }
            else if (config.dataType == "float32") {
                float* fptr = reinterpret_cast<float*>(&rawBits);
                rawValue = static_cast<double>(*fptr);
            }
            else {
                rawValue = 0.0;
            }
        }
        
        // 使用预编译表达式计算最终值
        double scaledValue = 0.0;
        if (config.compiledExpr) {
            scaledValue = config.compiledExpr->eval(rawValue);
        } else {
            // 如果表达式为空，直接使用原始值
            scaledValue = rawValue;
        }
        
        // 安全转换为int32_t：限制到 int32_t 范围，避免未定义行为
        if (scaledValue > 2147483647.0) {
            OutADStatus[channelIndex] = 2147483647;  // int32_t 最大值
        }
        else if (scaledValue < -2147483648.0) {
            OutADStatus[channelIndex] = -2147483648;  // int32_t 最小值
        }
        else {
            OutADStatus[channelIndex] = static_cast<int32_t>(scaledValue);
        }
    }
    
    {
        std::lock_guard<std::mutex> dataLock(g_dataMutexes[deviceIndex]);
        g_aiReadCount[deviceIndex] = -1;
    }
    return 1;
}

IOUI_API int __stdcall RefreshStreamingData(uint8 deviceIndex, BYTE* Data, unsigned int Size) {
    return 0;
}

