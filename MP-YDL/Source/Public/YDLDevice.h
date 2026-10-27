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
#include <condition_variable>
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
    bool SendGameState(const std::string& state);
    bool SendPlatformEffect(const std::string& effectType, bool isOpen, int intensity = 0, const std::string& customFlagID = "");
    /// 打包下发风扇/水/香味 —— 影动力协议要求这三者一次性合并发送 (官方 CustomMixEffect)。
    /// 只改其中一项时也要把另外两项的当前值带上, 否则会把它们关掉。
    bool SendMixEffect(float fanStrength, bool waterOpen, bool smellOpen);
    /// 只切换香味, 自动带上当前风扇/水状态 (避免把已开的风扇/水覆盖掉)。
    bool SendSmellEffect(bool smellOpen);
    void SendCylinder(const std::vector<float>& heightRatioList);
    void SendUserInfo(int score, const std::string& name = "", int ranking = 0);
    void SendGameAchievement(int score, bool isVictory = false, int victoryDuration = 0, int headShotCount = 0, const std::string& grade = "", const std::string& name = "", int ranking = 0);
    void SendContinueGameCoinInfo(int needCoins, int currentCoins);
    void SendGameParaResponse(int language, int difficultyLevel, int gameLevel, int playerVSMode, int deviceID);
    void SendRawMessage(const std::string& cmd, const std::string& para = "");

    // ---- SafeStop (设备级兜底) ----
    // YDL 原厂协议无真实复位反馈。EnterSafeStop 只承诺“已锁存并发送安全帧”；
    // 完成后通过回调上报 estimated settled (confirmed=false)。
    using SafeStateCallback = std::function<void(const std::string& payloadJson)>;
    void SetSafeStateCallback(SafeStateCallback callback);
    struct SafeStopRequest
    {
        int generation = 0;
        int minimumSettleMs = -1;
        float safeStopRate = -1.0f;
        float safeValue = 0.0f;
        std::string reason;
    };
    struct SafeStopResult
    {
        bool accepted = false;
        int estimatedMs = 0;
        int rampMs = 0;
        float startValue = 0.0f;
        float safeValue = 0.0f;
        std::string errorCode;
    };
    SafeStopResult EnterSafeStop(const SafeStopRequest& request);
    bool ClearSafeStop(int generation, bool* alreadyCleared = nullptr, std::string* errorCode = nullptr);
    void ResetSafeStopState();
    bool IsSafeStopLatched() const { return safeStopLatched_.load(); }
    int GetSafeStopSettleMs() const { return configuredSafeStopMarginMs_; }

    /// Serializes complete normal-output batches against SafeStop safe-frame batches.
    std::recursive_mutex& OutputWriteMutex() { return outputWriteMutex_; }

    // Receive handling (push model: events dispatched directly from receive thread)
    void SetMessageCallback(OnMessageReceivedDelegate callback);

    // State getters
    unsigned int GetKeyState() const;
    std::string GetGameState() const;
    int GetCurrentCoins() const;
    int GetNeedCoins() const;

    /// 播控端**回发**的游戏状态。
    ///
    /// <para>与 <see cref="GetGameState"/> 的区别很关键: 后者是"本端最后一次**发出**的状态"
    /// (SendGameState 也会写它), 拿它做输入通道等于把自己发的读回来 —— 看起来对, 实际是自环。
    /// 本方法只反映**收到**的状态, 专门用于 DI 回读。</para>
    std::string GetPlatformGameState() const;
    /// 是否已收到过播控端的 GamePara 应答。
    bool IsGameParaReceived() const;
    /// 播控端应答里的设备编号 (未收到返回 -1)。
    int GetPlatformDeviceId() const;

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
    bool SendToRemote(const char* data, int len);

    // UDP receive thread loop
    void ReceiveLoop();

    // 电缸节流发送线程 (协议建议 >=50ms 间隔)
    void CylinderLoop();
    bool SendCylinderImmediate(const std::vector<float>& heights);
    bool SendSafeStopInitialFrames(float initialCylinder);
    bool SendSafeStopRampFrame(float cylinderRatio);
    void SafeStopLoop();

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

    // ---- 播控端**回发**的观测值 (只由入站写; 与 currentGameState 严格分开) ----
    //
    // 为什么要另存一份: currentGameState 被 SendGameState 与入站处理**同时写**,
    // 用它做 DI 回读会把"我们刚发的"当成"播控端回的", 形成自环 —— 编排层据此判断
    // "平台已开始"会永远为真。这里只记入站, 才是真实的对方状态。
    std::atomic<bool> platformStateSeen_{false};
    std::string platformGameState_{YDLGameState::NULL_STATE}; // 由回调线程写, 读取方按快照用
    mutable std::mutex platformStateMutex_;

    // GamePara 应答观测 (协议 §5.1/§6.1: 游戏端请求, 播控端用同一 Cmd 回参数)
    std::atomic<bool> gameParaReceived_{false};
    std::atomic<int> platformDeviceId_{-1};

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
    std::mutex cylinderSendMutex;

    // SafeStop latch + controlled-ramp estimated settlement worker.
    std::atomic<bool> safeStopLatched_{false};
    std::recursive_mutex outputWriteMutex_;
    std::atomic<bool> safeFrameInProgress_{false};
    std::mutex safeStopMutex_;
    std::condition_variable safeStopCv_;
    std::thread safeStopThread_;
    bool safeStopThreadExit_ = false;
    bool safeStopPending_ = false;
    bool safeStopCompleted_ = false;
    bool safeStopCleared_ = true;
    long long safeStopStartMs_ = 0;
    int safeStopGeneration_ = 0;
    int safeStopRampMs_ = 0;
    int safeStopEstimatedMs_ = 0;
    float safeStopStartValue_ = 0.0f;
    float safeStopSafeValue_ = 0.0f;
    std::string safeStopReason_;
    SafeStateCallback safeStateCallback_;
    int configuredSafeStopMarginMs_ = 250;
    float configuredSafeStopRate_ = 0.5f;

    // 混合特效整组状态 (协议要求一次带上三项, 见 SendMixEffect)
    float lastFanStrength = 0.0f;
    bool lastWaterOpen = false;

    // ---- 真实链路健康计时 (steady clock 毫秒; 跨线程用 atomic) ----
    std::atomic<bool> platformSeen_{false};      // 是否收到过播控端消息
    std::atomic<long long> lastRecvMs_{0};       // 上次收到时刻
    std::atomic<bool> sendFault_{false};         // 最近一次发送是否失败
    std::atomic<long long> lastSendMs_{0};       // 上次成功发送时刻
    std::atomic<long long> lastMotionOutputMs_{0}; // 上次普通运动输出时刻 (不含安全帧/心跳)
    static constexpr long long kLinkTimeoutMs = 3000; // 链路在线判据: 3s 内收到过
    static constexpr long long kSafeStopLinkLossMs = 5000; // 运动中断链安全停止阈值: 避免 3s 心跳抖动误触发

    static long long NowMs();                    // steady_clock -> ms
    void LogStatusIfChanged();                   // 状态位变化时打一行 (不刷屏)
    std::string lastStatusLog_;
    std::mutex statusLogMutex_;
};
