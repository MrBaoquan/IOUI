/** Copyright (c) 2018 Hefei And Technology Co.,Ltd
 *  Author: MrBaoquan
 *  CreateTime: 2026-06-03
 *  Email: mrma617@gmail.com
 */
#pragma once

#include <string>
#include <thread>
#include <mutex>
#include <atomic>
#include <functional>
#include <map>
#include <vector>
#include <array>

#include <boost/asio.hpp>

// Protocol command types
namespace YDLCmd {
    const std::string GamePara = "GamePlatform_GamePara";
    const std::string GameState = "GamePlatform_GameState";
    const std::string Heart = "GamePlatform_Heart";
    const std::string PlatformEffect = "GamePlatform_PlatformEffect";
    const std::string ContinueGameRequest = "GamePlatform_ContinueGameRequest";
    const std::string ContinueGameCoinInfo = "GamePlatform_ContinueGameCoinInfo";
    const std::string ContinueGameStart = "GamePlatform_ContinueGameStart";
    const std::string UserInfo = "GamePlatform_UserInfo";
    const std::string GameAchievement = "GamePlatform_GameAchievement";
    const std::string KeyState = "GamePlatform_KeyState";
    const std::string Cylinder = "GamePlatform_Cylinder";
}

// Game state enum
namespace YDLGameState {
    const std::string NULL_STATE = "NULL";
    const std::string Opening = "Opening";
    const std::string Idle = "Idle";
    const std::string Prepare = "Prepare";
    const std::string Ready = "Ready";
    const std::string Playing = "Playing";
    const std::string Pause = "Pause";
    const std::string GameOver = "GameOver";
    const std::string GameClose = "GameClose";
}

// Platform effect type enum
namespace YDLEffectType {
    const std::string Action = "Action";
    const std::string Shoot = "Shoot";
    const std::string RoadFeelShake = "RoadFeelShake";
    const std::string Attacked = "Attacked";
    const std::string Wind = "Wind";
    const std::string Water = "Water";
    const std::string Hot = "Hot";
    const std::string Explode = "Explode";
    const std::string Crash = "Crash";
    const std::string JumpUp = "Jump_Up";
    const std::string JumpDown = "Jump_Down";
    const std::string TurnLeft = "Turn_Left";
    const std::string TurnRight = "Turn_Right";
    const std::string CustomActionEffect = "CustomActionEffect";
    const std::string Pose = "Pose";
    const std::string CustomMixEffect = "CustomMixEffect";
}

// Player key codes
namespace YDLKeyCode {
    constexpr unsigned int Up = 1U << 3;
    constexpr unsigned int Down = 1U << 4;
    constexpr unsigned int Left = 1U << 5;
    constexpr unsigned int Right = 1U << 6;
    constexpr unsigned int Front = 1U << 7;
    constexpr unsigned int Back = 1U << 8;
    constexpr unsigned int Fire = 1U << 9;
    constexpr unsigned int Skill = 1U << 10;
}

// Received message callback
typedef std::function<void(const std::string& cmd, const std::string& para)> OnMessageReceivedDelegate;

class YDLDevice
{
public:
    static YDLDevice& Instance();

    // Lifecycle
    int InitDevice(int devID);
    void StartHeartbeat();
    void Exit();
    void Reset();

    // Send commands to game
    void SendHeartbeat();
    void SendGameState(const std::string& state);
    void SendPlatformEffect(const std::string& effectType, bool isOpen, int intensity = 0, const std::string& customFlagID = "");
    void SendMixEffect(float fanStrength, bool waterOpen, bool smellOpen);
    /// 只切换香味, 自动带上当前风扇/水状态 (避免把已开的风扇/水覆盖掉)。
    void SendSmellEffect(bool smellOpen);
    void SendCylinder(const std::vector<float>& heightRatioList);
    void SendUserInfo(int score, const std::string& name = "", int ranking = 0);
    void SendGameAchievement(int score, bool isVictory = false, int victoryDuration = 0, int headShotCount = 0, const std::string& grade = "", const std::string& name = "", int ranking = 0);
    void SendContinueGameCoinInfo(int needCoins, int currentCoins);
    void SendGameParaResponse(int language, int difficultyLevel, int gameLevel, int playerVSMode, int deviceID);
    void SendRawMessage(const std::string& cmd, const std::string& para = "");

    // Receive handling (push model: events dispatched directly from receive thread)
    void SetMessageCallback(OnMessageReceivedDelegate callback);

    // State getters
    unsigned int GetKeyState() const;
    std::string GetGameState() const;
    int GetCurrentCoins() const;
    int GetNeedCoins() const;

    // Config getters
    std::string GetRemoteIP() const { return remoteIP; }
    int GetRemotePort() const { return remotePort; }
    int GetLocalPort() const { return localPort; }

    // ---- 真实链路健康 (供安全/运行态域 DI[0..15]; 非 DO 命令回显) ----
    //
    // 原厂协议未提供"平台状态查询", 但下列信号可由本端**真实观测**得出, 因此可以如实上报:
    //   system_ready (DI[0])  : 设备已开且本端 UDP 已成功绑定, 可接受运动/特效命令
    //   fault_active (DI[5])  : 绑定失败 或 最近一次发送失败
    //   busy         (DI[7])  : 最近 windowMs 内有过下发
    //   interlock_ok (DI[46]) : 近期收到过播控端消息 (链路在线) —— 断链时联锁不成立
    bool IsReady() const;
    bool HasFault() const;
    bool IsBusy(int windowMs = 200) const;
    bool IsLinkAlive() const;
    /// 距上次收到播控端消息的毫秒数; 从未收到返回 -1。
    long long GetLastRecvAgeMs() const;

    // JSON 字符串转义/反转义 —— 纯工具, 供插件通道层复用
    static std::string JsonEscape(const std::string& in);
    static std::string JsonUnescape(const std::string& in);

private:
    YDLDevice();
    ~YDLDevice();
    YDLDevice(const YDLDevice&) = delete;
    YDLDevice& operator=(const YDLDevice&) = delete;

    std::string BuildNetMsgJson(const std::string& cmd, const std::string& para = "");

    // 从 JSON 中取字符串字段 (容忍空白与转义)
    static bool TryGetJsonString(const std::string& json, const char* field, std::string& out);

    // 从 JSON 中取字段的**原始值文本** (对象/数组/标量; 字符串则反转义)。
    // 协议: Para 是嵌套对象, 需要原样取出再二次解析。
    static bool TryGetJsonRawValue(const std::string& json, const char* field, std::string& out);

    // UDP send helper
    void SendToRemote(const char* data, int len);

    // UDP receive thread loop
    void ReceiveLoop();

    // 电缸节流发送线程 (协议建议 >=50ms 间隔)
    void CylinderLoop();

    // Parse received content, update state, push event
    void HandleReceivedMessage(const std::string& content);

private:
    // boost::asio UDP
    boost::asio::io_context ioContext_;
    boost::asio::ip::udp::socket udpSocket_{ioContext_};
    boost::asio::ip::udp::endpoint remoteEndpoint_;

    // Receive thread
    std::thread recvThread_;
    std::atomic<bool> recvExit_{false};

    // Receive buffer
    std::array<char, 4096> recvBuf_{};

    std::string remoteIP = "127.0.0.1";
    int remotePort = 30121;
    int localPort = 30120;
    bool bindOk = false;
    bool started = false;

    // Game state
    std::atomic<unsigned int> keyState{0};
    std::string currentGameState = YDLGameState::NULL_STATE;
    int currentCoins = 0;
    int needCoins = 0;

    // Callback
    OnMessageReceivedDelegate messageCallback;
    std::mutex callbackMutex;

    // Heartbeat
    std::atomic<bool> heartbeatRunning{false};
    std::thread heartbeatThread;
    int heartbeatIntervalMs = 1000;

    // 电缸节流 (协议建议 >=50ms): 只保留"最新目标值", 由独立线程按最小间隔发送
    std::atomic<bool> cylinderRunning{false};
    std::thread cylinderThread;
    std::mutex cylinderMutex;
    std::vector<float> pendingCylinder;
    std::vector<float> lastSentCylinder;
    bool cylinderDirty = false;
    int cylinderIntervalMs = 50;

    // 混合特效需要带上"当前"风扇/水状态, 否则会把手动开的风扇/水覆盖掉
    float lastFanStrength = 0.0f;
    bool lastWaterOpen = false;

    // ---- 真实链路健康计时 (steady clock 毫秒; 跨线程用 atomic) ----
    std::atomic<bool> platformSeen_{false};      // 是否收到过播控端消息
    std::atomic<long long> lastRecvMs_{0};       // 上次收到时刻
    std::atomic<bool> sendFault_{false};         // 最近一次发送是否失败
    std::atomic<long long> lastSendMs_{0};       // 上次成功发送时刻
    static constexpr long long kLinkTimeoutMs = 3000; // 链路在线判据: 3s 内收到过

    static long long NowMs();                    // steady_clock -> ms
    void LogStatusIfChanged();                   // 状态位变化时打一行 (不刷屏)
    std::string lastStatusLog_;
    std::mutex statusLogMutex_;
};
