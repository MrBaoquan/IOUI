/** Copyright (c) 2018 Hefei And Technology Co.,Ltd
 *  Author: MrBaoquan
 *  CreateTime: 2026-06-03
 *  Email: mrma617@gmail.com
 */
#include <stdlib.h>
#include <cstdio>
#include <vector>
#include <map>
#include <mutex>
#include <string>
#include <cstring>
#include <sstream>
#include <algorithm>
#include "IOUI.h"
#include "IOUIChannelHelper.hpp"

#include "json/single_include/nlohmann/json.hpp"
// 注意顺序: YDLDevice.h 依赖 boost/asio (需要新版 winsock2.h),
// 必须排在会拉入 <windows.h> (进而旧 winsock.h) 的头之前。
#include "YDLDevice.h"
#include "IOUILog.hpp"
#include "Paths.hpp"

// 统一插件日志: 落点 <DLL 目录>/Logs/MP-YDL.log (与宿主日志同目录便于一起取证)
// 级别可用环境变量 IOUI_LOG_LEVEL 现场调整, 无需重编译。
#define MP_YDL_LOGI(...) IOUI_LOGI(__VA_ARGS__)
#define MP_YDL_LOGE(...) IOUI_LOGE(__VA_ARGS__)

namespace dh = DevelopHelper;

// 插件声明的通道数 —— 播控联动用到 DO[64..68] / DI[64..73], 必须同步抬高,
// 否则宿主按声明分配缓冲区, 那些位根本不会被读写 (静默失效)。
static constexpr int YDL_OUTPUT_COUNT = 66;  // DO[0..65]
static constexpr int YDL_INPUT_COUNT  = 74;  // DI[0..73]

DeviceInfo devInfo;
std::map<uint8, ioui::PluginChannelBinding> g_channelBindings;

// ========== IOUI Interface ==========

IOUI_API DeviceInfo* IOUI_CALL Initialize()
{
    // 统一日志: 初始化一次 (幂等), 落点 <DLL目录>/Logs/MP-YDL.log
    IOUI::Log::Init("MP-YDL");

    devInfo.InputCount = YDL_INPUT_COUNT;
    devInfo.OutputCount = YDL_OUTPUT_COUNT;
    // AD 域必须非 0, 否则宿主 ExternalIO 会跳过 GetDeviceAD (if (axisCount > 0)),
    // 使 AD[5] 成为永远读不到的死代码 (声明与实现/文档矛盾)。
    // 统一协议把"平台姿态实际值域"定义为 AD[0..15], 这里按该块声明。
    devInfo.AxisCount = 16;
    return &devInfo;
}

IOUI_API int IOUI_CALL SetPluginRuntimeRoot(const char* runtimeRoot)
{
    if (!runtimeRoot || runtimeRoot[0] == '\0')
        return 0;
    dh::Paths::Instance().SetRuntimeRoot(runtimeRoot);
    return 1;
}

IOUI_API int IOUI_CALL OpenDevice(uint8 deviceIndex)
{
    if (!YDLDevice::Instance().InitDevice((int)deviceIndex))
        return 0;
    YDLDevice::Instance().ResetSafeStopState();

    // SafeStop 完成事件通过既有 _event 通道上报；不新增 IOUI ABI。
    YDLDevice::Instance().SetSafeStateCallback([deviceIndex](const std::string& payloadJson) {
        auto it = g_channelBindings.find(deviceIndex);
        if (it != g_channelBindings.end())
            it->second.DispatchEventJson(deviceIndex, "plugin.safety.stateChanged", payloadJson);
    });

    // Auto-start heartbeat (1s interval)
    YDLDevice::Instance().StartHeartbeat();

    // Set up message callback to forward events via channel
    YDLDevice::Instance().SetMessageCallback([deviceIndex](const std::string& cmd, const std::string& para) {
        auto it = g_channelBindings.find(deviceIndex);
        if (it == g_channelBindings.end())
            return;

        // 事件体自身必须是合法 JSON: cmd 需转义; para 若本身是 JSON 对象/数组则原样内嵌,
        // 否则按字符串转义内嵌 (旧实现直接拼接引号, 遇到含 " 的 para 会产出非法 JSON)。
        std::string paraJson;
        if (para.empty())
        {
            paraJson = "null";
        }
        else
        {
            const char f = para.front();
            if (f == '{' || f == '[')
                paraJson = para;
            else
                paraJson = "\"" + YDLDevice::JsonEscape(para) + "\"";
        }

        std::string eventJson =
            "{\"cmd\":\"" + YDLDevice::JsonEscape(cmd) + "\",\"para\":" + paraJson + "}";
        it->second.DispatchEventJson(deviceIndex, cmd, eventJson);
    });

    return 1;
}

IOUI_API int IOUI_CALL CloseDevice(uint8 deviceIndex)
{
    YDLDevice::Instance().SetMessageCallback(nullptr);
    YDLDevice::Instance().SetSafeStateCallback(nullptr);
    YDLDevice::Instance().Exit();
    g_channelBindings.erase(deviceIndex);
    return 1;
}

// ========== Digital Output Control ==========
// Standard motion-channel-v1 ABI:
//   DO[6]   : z/heave → Cylinder HeightRatioList (0..1000 → 0.0..1.0)
//   DO[16]  : water    ┐
//   DO[18]  : wind     ├─ 合并为一条 CustomMixEffect (打包下发, 见下)
//   DO[24]  : scent    ┘
//   DO[20]  : hot      → PlatformEffect Hot
//   DO[22]  : vibrate  → PlatformEffect RoadFeelShake
//   DO[48]  : shoot    → PlatformEffect Shoot  (hw_aux_1, 游戏动作)
//   DO[49]  : action   → PlatformEffect Action  (hw_aux_2, 游戏动作)
// Heartbeat: 自动 1s 间隔，无需 DO 控制

static constexpr int CH_HEAVE   = 6;
static constexpr int CH_WATER   = 16;
static constexpr int CH_WIND    = 18;
static constexpr int CH_HOT     = 20;
static constexpr int CH_VIBRATE = 22;
static constexpr int CH_SCENT   = 24;
static constexpr int CH_SHOOT   = 48;  // hw_aux_1
static constexpr int CH_ACTION  = 49;  // hw_aux_2

// ---- 播控联动 (厂商私有扩展区 DO[64+], 见统一通道协议 §3.4) ----
//
// 影动力要求播控端收到**游戏端就绪**后才进入控制态 (原厂协议 §5.2 "必需")。
// 按 IOHUB 既有约定, 这里**一个通道就是一条命令**, 不搞"每个状态占一个通道":
//   写非 0 → 发对应 GameState; 发送完该通道回读即复位 (output_hold=false 语义)。
// 因此作者写一次就是一条报文, 不需要先拉低再拉高。
static constexpr int CH_GAME_READY = 64;  // → GameState=Ready     (协议 §5.2 的"游戏端就绪")
static constexpr int CH_GAME_OVER  = 65;  // → GameState=GameOver  (播控端据此结算)

struct GameStateChannel {
    int channel;
    const char* state;
};

static const GameStateChannel gameStateChannels[] = {
    { CH_GAME_READY, "Ready"    },
    { CH_GAME_OVER,  "GameOver" },
};
static constexpr int GAME_STATE_CHANNEL_COUNT = 2;

// ---- 播控端回发状态 (DI[64..72], one-hot) ----
//
// 与上方输出通道严格分开: 这里回读的是**播控端发来的** GameState, 不是我们刚发的。
// 若拿 currentGameState 当源, 会把自身发送读成"平台已回复", 形成自环。
static const char* platformStateNames[] = {
    "NULL", "Opening", "Idle", "Prepare", "Ready",
    "Playing", "Pause", "GameOver", "GameClose",
};
static constexpr int PLATFORM_STATE_COUNT = 9;
static constexpr int DI_PLATFORM_STATE_BASE = 64;  // DI[64..72]
static constexpr int DI_GAME_PARAM_RECEIVED = 73;

// ---- 打包下发的一组: 风扇 / 水 / 香味 ----
//
// 影动力协议要求这三者**一次性合并下发**(原厂约束): 它们本来就是同一个"混合特效"语义,
// 官方为此提供了 `CustomMixEffect` —— 一条报文本就同时携带 FanStrength/WaterOpen/SmellOpen。
// 旧实现按通道各发一条 (风 → PlatformEffect Wind、水 → PlatformEffect Water、
// 香 → CustomMixEffect), 同一 tick 内三条报文互相覆盖, 现场表现为"开了又被关掉"。
// 现在这三者任一变化时, 只用本 tick 的完整意图发**一条** CustomMixEffect。
static constexpr int MIX_CHANNELS[] = { CH_WIND, CH_WATER, CH_SCENT };
static constexpr int MIX_CHANNEL_COUNT = 3;

// ---- 逐个下发的特效 (各自独立 EffectType, 不属于混合特效语义) ----
static const char* soloEffectNames[] = {
    "Hot",           // [0] CH_HOT
    "RoadFeelShake", // [1] CH_VIBRATE
};
static constexpr int soloEffectChannels[] = {
    CH_HOT, CH_VIBRATE
};
static constexpr int SOLO_EFFECT_COUNT = 2;

// 游戏动作通道 (硬件扩展域)
static const char* gameActionNames[] = {
    "Shoot",   // [0] CH_SHOOT
    "Action",  // [1] CH_ACTION
};
static constexpr int gameActionChannels[] = {
    CH_SHOOT, CH_ACTION
};
static constexpr int GAME_ACTION_COUNT = 2;

static short prevDO[YDL_OUTPUT_COUNT] = {};
static short lastHeave = 0;

/// DO 值 → 风扇强度 (0..1)。
/// 与旧 SendPlatformEffect 的换算保持一致: 1 表示"开"(满强度), >1 才当作百分比强度。
static float WindToFanStrength(short doValue)
{
    if (doValue == 0)
        return 0.0f;
    int abs = std::abs(static_cast<int>(doValue));
    if (abs <= 1)
        return 1.0f;
    float ratio = abs / 100.0f;
    return ratio > 1.0f ? 1.0f : ratio;
}

IOUI_API int IOUI_CALL SetDeviceDO(uint8 deviceIndex, short* InDOStatus)
{
    // One latch+write critical section: SafeStop cannot interleave inside a normal batch.
    std::lock_guard<std::recursive_mutex> outputLock(YDLDevice::Instance().OutputWriteMutex());
    // SafeStop 已锁存时拒绝普通 DO，防止旧 motion 帧在安全帧后重新打开设备。
    if (YDLDevice::Instance().IsSafeStopLatched())
        return 1;

    // ---- 6. z/heave → Cylinder ----
    if (InDOStatus[CH_HEAVE] != prevDO[CH_HEAVE])
    {
        float height = InDOStatus[CH_HEAVE] / 1000.0f;
        if (height < 0.0f) height = 0.0f;
        if (height > 1.0f) height = 1.0f;
        std::vector<float> heights = { height };
        YDLDevice::Instance().SendCylinder(heights);
        lastHeave = InDOStatus[CH_HEAVE];  // 记录实际值供 AD[5] 回读
    }

    // ---- 混合特效 (风扇 / 水 / 香味): 任一变化 → 只发一条 CustomMixEffect ----
    // 用 InDOStatus 现算三者, 而不是靠"记住上一次" —— SetDeviceDO 拿到的本来就是完整意图,
    // 这样即使其中一路从未变过, 合并报文里也带着它当前正确的值, 不会把它关掉。
    bool mixChanged = false;
    for (int i = 0; i < MIX_CHANNEL_COUNT; ++i)
    {
        int ch = MIX_CHANNELS[i];
        if (InDOStatus[ch] != prevDO[ch])
        {
            mixChanged = true;
            break;
        }
    }
    if (mixChanged)
    {
        YDLDevice::Instance().SendMixEffect(
            WindToFanStrength(InDOStatus[CH_WIND]),
            InDOStatus[CH_WATER] != 0,
            InDOStatus[CH_SCENT] != 0);
    }

    // ---- 其余环境特效: 逐个下发 (Hot / RoadFeelShake) ----
    for (int i = 0; i < SOLO_EFFECT_COUNT; ++i)
    {
        int ch = soloEffectChannels[i];
        if (InDOStatus[ch] != prevDO[ch])
        {
            bool isOpen = (InDOStatus[ch] != 0);
            int intensity = isOpen ? std::abs(static_cast<int>(InDOStatus[ch])) : 0;
            YDLDevice::Instance().SendPlatformEffect(soloEffectNames[i], isOpen, intensity);
        }
    }

    // ---- 游戏动作通道 (硬件扩展域) ----
    for (int i = 0; i < GAME_ACTION_COUNT; ++i)
    {
        int ch = gameActionChannels[i];
        if (InDOStatus[ch] != prevDO[ch])
        {
            bool isOpen = (InDOStatus[ch] != 0);
            int intensity = isOpen ? std::abs(static_cast<int>(InDOStatus[ch])) : 0;
            YDLDevice::Instance().SendPlatformEffect(gameActionNames[i], isOpen, intensity);
        }
    }

    // ---- 播控联动: 游戏状态宣告 ----
    //
    // 协议 §5.2 把状态同步列为"必需"。这里提供**原语**: 由作者在 .motion 里决定何时宣告 ——
    // 插件不自作时序判断 (那会把"编排"和"平台握手"耦合成一个不可调试的黑盒)。
    //
    // 触发语义: 值**变化**到非 0 时发一条; 发送完该通道回读即复位 (见 GetDeviceDO)。
    // 不逐帧重发 —— 宿主每帧强制全量推 DO (FlushDO @60fps), 若按"非 0 即发"会让
    // 一个保持住的通道 60Hz 重发。
    for (int i = 0; i < GAME_STATE_CHANNEL_COUNT; ++i)
    {
        const auto& entry = gameStateChannels[i];
        if (InDOStatus[entry.channel] == 0 || InDOStatus[entry.channel] == prevDO[entry.channel])
            continue;

        YDLDevice::Instance().SendGameState(entry.state);
        MP_YDL_LOGI("YDL game-state out: ch=%d %s\n", entry.channel, entry.state);
    }

    // save previous state
    std::memcpy(prevDO, InDOStatus, sizeof(prevDO));

    return 1;
}

IOUI_API int IOUI_CALL GetDeviceDO(uint8 deviceIndex, short* OutDOStatus)
{
    // DO readback: return last sent values
    std::memcpy(OutDOStatus, prevDO, sizeof(short) * YDL_OUTPUT_COUNT);

    // 播控联动的两条命令通道**发送完即复位** (IOHUB output_hold=false 语义):
    // 回读恒为 0, 于是"这一位是瞬时触发"这件事对宿主与作者都是可见的 ——
    // 而不是留在 1 上让人以为它是个持续状态。
    //
    // 注意复位的是**回读**, 不是比较状态: 比较状态若一并归零, 宿主每帧强制全量推 DO
    // (FlushDO @60fps) 会让保持住的通道 60Hz 重发。
    for (int i = 0; i < GAME_STATE_CHANNEL_COUNT; ++i)
        OutDOStatus[gameStateChannels[i].channel] = 0;

    return 1;
}

// ========== Digital Input ==========
// DI 独立开关量 (0/1):
// 安全与运行态域 DI[0..15] + DI[46] —— **真实链路健康**, 非 DO 命令回显:
//   DI[0]  system_ready  = 本端 UDP 已绑定且设备已开, 可接受命令
//   DI[5]  fault_active  = 绑定失败 或 最近一次发送失败
//   DI[7]  busy          = 最近 200ms 内有下发
//   DI[46] interlock_ok  = 近期(<=3s)收到过播控端消息 (断链 → 联锁不成立)
// 环境特效状态域 DI[16..31]:
//   DI[16]: water_on, DI[18]: wind_on, DI[20]: hot_on, DI[22]: vibrate_on, DI[24]: scent_on
// 硬件扩展状态域 DI[48..63]:
//   DI[48]: shoot_on (hw_aux_1 状态回读)
//   DI[49]: action_on (hw_aux_2 状态回读)
//   DI[56]: key_Up, DI[57]: key_Down, DI[58]: key_Left, DI[59]: key_Right
//   DI[60]: key_Front, DI[61]: key_Back, DI[62]: key_Fire, DI[63]: key_Skill

IOUI_API int IOUI_CALL GetDeviceDI(uint8 deviceIndex, BYTE* OutDIStatus)
{
    // ---- 安全与运行态域: 由本端真实观测的链路健康驱动 ----
    {
        auto& ydl = YDLDevice::Instance();
        OutDIStatus[0] = ydl.IsReady() ? 1 : 0;      // system_ready
        OutDIStatus[5] = ydl.HasFault() ? 1 : 0;     // fault_active
        OutDIStatus[7] = ydl.IsBusy() ? 1 : 0;       // busy
        OutDIStatus[46] = ydl.IsLinkAlive() ? 1 : 0; // interlock_ok
    }

    // 环境特效状态回读
    OutDIStatus[16] = (prevDO[16] != 0) ? 1 : 0; // water_on
    OutDIStatus[18] = (prevDO[18] != 0) ? 1 : 0; // wind_on
    OutDIStatus[20] = (prevDO[20] != 0) ? 1 : 0; // hot_on
    OutDIStatus[22] = (prevDO[22] != 0) ? 1 : 0; // vibrate_on
    OutDIStatus[24] = (prevDO[24] != 0) ? 1 : 0; // scent_on

    // 游戏动作状态回读
    OutDIStatus[48] = (prevDO[48] != 0) ? 1 : 0; // shoot_on
    OutDIStatus[49] = (prevDO[49] != 0) ? 1 : 0; // action_on

    // 按键 → 独立开关 (项目硬件扩展输入域)
    unsigned int ks = YDLDevice::Instance().GetKeyState();
    OutDIStatus[56] = (ks & (1U << 3)) ? 1 : 0;  // Up
    OutDIStatus[57] = (ks & (1U << 4)) ? 1 : 0;  // Down
    OutDIStatus[58] = (ks & (1U << 5)) ? 1 : 0;  // Left
    OutDIStatus[59] = (ks & (1U << 6)) ? 1 : 0;  // Right
    OutDIStatus[60] = (ks & (1U << 7)) ? 1 : 0;  // Front
    OutDIStatus[61] = (ks & (1U << 8)) ? 1 : 0;  // Back
    OutDIStatus[62] = (ks & (1U << 9)) ? 1 : 0;  // Fire
    OutDIStatus[63] = (ks & (1U << 10)) ? 1 : 0; // Skill

    // ---- 播控联动: 播控端**回发**的游戏状态 (DI[64..72], one-hot) ----
    //
    // 源必须是 GetPlatformGameState (只由入站写), 不能用 GetGameState ——
    // 后者含本端刚发出的状态, 编排层读它会永远看到"平台已回复"。
    {
        auto& ydl = YDLDevice::Instance();
        std::string platformState = ydl.GetPlatformGameState();
        for (int i = 0; i < PLATFORM_STATE_COUNT; ++i)
        {
            OutDIStatus[DI_PLATFORM_STATE_BASE + i] =
                (platformState == platformStateNames[i]) ? 1 : 0;
        }
        OutDIStatus[DI_GAME_PARAM_RECEIVED] = ydl.IsGameParaReceived() ? 1 : 0;
    }

    // 变化时打印宿主实际读到的 DI (证明安全/按键状态位按预期输出; 供自动化闭环断言)
    {
        static std::mutex diLogMutex;
        static std::string lastDiLog;
        char buf[256];
        // 播控联动回读位一并打印 —— 否则"平台是否回发过状态"在日志里看不见,
        // 现场只能靠猜 (这正是本轮要消灭的那类不可观测)。
        std::string platformState = YDLDevice::Instance().GetPlatformGameState();
        std::snprintf(buf, sizeof(buf),
            "DI[0]=%d DI[5]=%d DI[7]=%d DI[46]=%d keys56..63=%d%d%d%d%d%d%d%d "
            "platform=%s param_recv=%d",
            OutDIStatus[0], OutDIStatus[5], OutDIStatus[7], OutDIStatus[46],
            OutDIStatus[56], OutDIStatus[57], OutDIStatus[58], OutDIStatus[59],
            OutDIStatus[60], OutDIStatus[61], OutDIStatus[62], OutDIStatus[63],
            platformState.c_str(), OutDIStatus[DI_GAME_PARAM_RECEIVED]);
        std::lock_guard<std::mutex> lock(diLogMutex);
        if (buf != lastDiLog)
        {
            lastDiLog = buf;
            MP_YDL_LOGI("host DI read: %s\n", buf);
        }
    }

    return 1;
}

// ========== Analog Input ==========
// 平台姿态实际值域 AD[0..15]:
//   AD[5]: actual_z → 电缸高度反馈 (最后下发值，0..1000)

IOUI_API int IOUI_CALL GetDeviceAD(uint8 deviceIndex, short* OutADStatus)
{
    OutADStatus[5] = lastHeave;  // actual_z
    return 1;
}

// ========== Streaming Data (ABI required, return 0 — push model) ==========
IOUI_API int IOUI_CALL RefreshStreamingData(uint8 deviceIndex, BYTE* Data, unsigned int Size)
{
    return 0;
}

// ========== Channel Interface ==========

static std::string BuildCapabilitiesJson()
{
    std::string json = R"({
  "plugin": "MP-YDL",
  "version": 1,
  "rpc": true,
  "event": true,
  "message": true,
  "safety": {
    "supportsSafeStop": true,
    "stopTopic": "plugin.safety.stop",
    "clearTopic": "plugin.safety.clear",
    "completionTopic": "plugin.safety.stateChanged",
    "completionMode": "estimated",
    "confirmedAvailable": false,
    "estimatedSettleMs": __SAFE_STOP_SETTLE_MS__
  },
  "channels": [
    { "name": "_capabilities", "direction": "bidirectional", "contentType": "application/json", "mode": "request" },
    { "name": "_event", "direction": "plugin_to_host", "contentType": "application/json", "mode": "event" },
    { "name": "_rpc.req", "direction": "host_to_plugin", "contentType": "application/json", "mode": "request" },
    { "name": "_rpc.res", "direction": "plugin_to_host", "contentType": "application/json", "mode": "response" },
    { "name": "plugin.safety.stop", "direction": "host_to_plugin", "contentType": "application/json", "mode": "request" },
    { "name": "plugin.safety.clear", "direction": "host_to_plugin", "contentType": "application/json", "mode": "request" },
    { "name": "plugin.safety.stateChanged", "direction": "plugin_to_host", "contentType": "application/json", "mode": "event" },
    { "name": "ydl.effect", "direction": "host_to_plugin", "contentType": "application/json", "mode": "message" },
    { "name": "ydl.cylinder", "direction": "host_to_plugin", "contentType": "application/json", "mode": "message" },
    { "name": "ydl.state", "direction": "host_to_plugin", "contentType": "application/json", "mode": "message" },
    { "name": "ydl.gamestate", "direction": "host_to_plugin", "contentType": "application/json", "mode": "message" },
    { "name": "ydl.coin", "direction": "bidirectional", "contentType": "application/json", "mode": "event" }
  ],
  "feedback": {
    "derived": {
      "system_ready": 0,
      "fault_active": 5,
      "busy": 7,
      "interlock_ok": 46
    },
    "commanded_echo": {
      "di": [16, 18, 20, 22, 24, 48, 49],
      "ad": [5],
      "note": "指令回显 (非实测): 原厂协议未提供平台状态查询; 这些值等于最近一次下发命令, 不代表硬件真实状态"
    }
  },
  "motion": {
    "channel_range": [
      { "channel": "OAxis_06", "min": 0, "max": 1000, "unit": "" }
    ],
    "ui": {
      "axes": [
        {
          "channel": 6,
          "key": "OAxis_06",
          "label": "升沉 / 电缸",
          "unit": "",
          "min": 0,
          "max": 1000,
          "step": 10,
          "neutral": 0,
          "presets": [300, 500, 800]
        }
      ],
      "feedback": {
        "di": [
          { "key": "Button_00", "label": "SystemReady", "role": "ready" },
          { "key": "Button_05", "label": "Fault", "role": "fault" },
          { "key": "Button_46", "label": "FeedbackAlive", "role": "link" }
        ],
        "ad": [
          { "key": "Axis_05", "label": "ActualZ", "unit": "", "scale": 1 }
        ]
      },
      "notes": "影动力无回中标准命令；电缸工程量为 0..1000。"
    }
  }
})";
    const std::string placeholder = "__SAFE_STOP_SETTLE_MS__";
    const auto settlePos = json.find(placeholder);
    if (settlePos != std::string::npos)
        json.replace(settlePos, placeholder.size(), std::to_string(YDLDevice::Instance().GetSafeStopSettleMs()));
    return json;
}

static std::string ExtractJsonStringField(const std::string& json, const char* fieldName)
{
    if (!fieldName) return std::string();

    const std::string token = std::string("\"") + fieldName + "\"";
    const auto fieldPos = json.find(token);
    if (fieldPos == std::string::npos) return std::string();

    const auto colonPos = json.find(':', fieldPos + token.size());
    if (colonPos == std::string::npos) return std::string();

    const auto firstQuote = json.find('"', colonPos + 1);
    if (firstQuote == std::string::npos) return std::string();

    const auto secondQuote = json.find('"', firstQuote + 1);
    if (secondQuote == std::string::npos) return std::string();

    return json.substr(firstQuote + 1, secondQuote - firstQuote - 1);
}

static int ExtractJsonIntField(const std::string& json, const char* fieldName, int fallback)
{
    if (!fieldName) return fallback;
    const std::string token = std::string("\"") + fieldName + "\"";
    const auto fieldPos = json.find(token);
    if (fieldPos == std::string::npos) return fallback;
    const auto colonPos = json.find(':', fieldPos + token.size());
    if (colonPos == std::string::npos) return fallback;
    const char* start = json.c_str() + colonPos + 1;
    while (*start == ' ' || *start == '\t' || *start == '\r' || *start == '\n') ++start;
    char* end = nullptr;
    long value = std::strtol(start, &end, 10);
    return end == start ? fallback : static_cast<int>(value);
}

IOUI_API int IOUI_CALL WritePluginChannel(uint8 deviceIndex, const char* channelName, const BYTE* data, unsigned int size)
{
    auto it = g_channelBindings.find(deviceIndex);
    if (it == g_channelBindings.end() || !channelName)
        return 0;

    std::string ch(channelName);

    // Capabilities request
    if (ch == ioui::ReservedChannels::Capabilities)
    {
        return it->second.DispatchText(deviceIndex, ioui::ReservedChannels::Capabilities, BuildCapabilitiesJson());
    }

    // RPC request
    if (ch == ioui::ReservedChannels::RpcRequest)
    {
        const std::string request = ioui::BytesToString(data, size);
        const std::string requestId = ExtractJsonStringField(request, "requestId");
        const std::string topic = ExtractJsonStringField(request, "topic");

        if (topic == "plugin.capabilities" || topic == "ydl.capabilities")
        {
            return it->second.DispatchRpcResponseJson(deviceIndex, requestId, true, BuildCapabilitiesJson());
        }

        if (topic == "ydl.state")
        {
            // Return current state
            std::string stateJson = "{\"gameState\":\"" + YDLDevice::Instance().GetGameState()
                + "\",\"keyState\":" + std::to_string(YDLDevice::Instance().GetKeyState())
                + ",\"currentCoins\":" + std::to_string(YDLDevice::Instance().GetCurrentCoins())
                + ",\"needCoins\":" + std::to_string(YDLDevice::Instance().GetNeedCoins()) + "}";
            return it->second.DispatchRpcResponseJson(deviceIndex, requestId, true, stateJson);
        }

        if (topic == "plugin.safety.stop")
        {
            // RequestChannel uses the standard RPC envelope: requestId/topic/payload.
            // Safety parameters must come from payload, never from envelope top level.
            int generation = 0;
            int settleMs = -1;
            float safeStopRate = -1.0f;
            float safeValue = 0.0f;
            std::string reason;
            try
            {
                const auto envelope = nlohmann::json::parse(request);
                auto payload = envelope.value("payload", nlohmann::json::object());
                if (payload.is_string())
                    payload = nlohmann::json::parse(payload.get<std::string>());
                if (payload.is_object())
                {
                    generation = payload.value("generation", 0);
                    settleMs = payload.value("estimatedSettleMs", -1);
                    safeStopRate = payload.value("safeStopRate", -1.0f);
                    safeValue = payload.value("safeValue", 0.0f);
                    reason = payload.value("reason", std::string());
                }
            }
            catch (...)
            {
                return it->second.DispatchRpcResponseJson(
                    deviceIndex, requestId, false, std::string(),
                    "invalid_payload", "safe stop payload is not valid JSON");
            }

            if (generation <= 0)
            {
                return it->second.DispatchRpcResponseJson(
                    deviceIndex, requestId, false, std::string(),
                    "invalid_generation", "safe stop requires generation > 0");
            }

            YDLDevice::SafeStopRequest safeRequest;
            safeRequest.generation = generation;
            safeRequest.minimumSettleMs = settleMs;
            safeRequest.safeStopRate = safeStopRate;
            safeRequest.safeValue = safeValue;
            safeRequest.reason = reason;

            const auto safeResult = YDLDevice::Instance().EnterSafeStop(safeRequest);
            if (!safeResult.accepted)
            {
                const std::string message = safeResult.errorCode == "safe_frames_failed"
                    ? "one or more safety frames could not be sent; latch remains active"
                    : "MP-YDL device is not open";
                return it->second.DispatchRpcResponseJson(
                    deviceIndex, requestId, false, std::string(), safeResult.errorCode, message);
            }
            std::ostringstream payload;
            payload << "{\"accepted\":true,\"completionMode\":\"estimated\""
                    << ",\"estimatedMs\":" << safeResult.estimatedMs
                    << ",\"rampMs\":" << safeResult.rampMs
                    << ",\"startValue\":" << safeResult.startValue
                    << ",\"safeValue\":" << safeResult.safeValue
                    << ",\"generation\":" << generation
                    << ",\"latched\":true,\"confirmed\":false}";
            return it->second.DispatchRpcResponseJson(deviceIndex, requestId, true, payload.str());
        }

        if (topic == "plugin.safety.clear")
        {
            int generation = 0;
            try
            {
                const auto envelope = nlohmann::json::parse(request);
                auto payload = envelope.value("payload", nlohmann::json::object());
                if (payload.is_string())
                    payload = nlohmann::json::parse(payload.get<std::string>());
                if (payload.is_object())
                    generation = payload.value("generation", 0);
            }
            catch (...)
            {
                return it->second.DispatchRpcResponseJson(
                    deviceIndex, requestId, false, std::string(),
                    "invalid_payload", "safe clear payload is not valid JSON");
            }
            if (generation <= 0)
            {
                return it->second.DispatchRpcResponseJson(
                    deviceIndex, requestId, false, std::string(),
                    "invalid_generation", "safe clear requires generation > 0");
            }
            bool alreadyCleared = false;
            std::string clearError;
            if (!YDLDevice::Instance().ClearSafeStop(generation, &alreadyCleared, &clearError))
            {
                const std::string message = clearError == "safe_stop_in_progress"
                    ? "SafeStop controlled ramp is still in progress"
                    : clearError == "generation_mismatch"
                        ? "generation does not match the active SafeStop"
                        : clearError == "safe_stop_not_completed"
                            ? "SafeStop did not complete safely; explicit reset remains required"
                            : "no completed SafeStop is available to clear";
                return it->second.DispatchRpcResponseJson(
                    deviceIndex, requestId, false, std::string(), clearError, message);
            }
            std::string payload = "{\"accepted\":true,\"generation\":" + std::to_string(generation)
                + ",\"latched\":false,\"alreadyCleared\":"
                + (alreadyCleared ? "true" : "false") + "}";
            return it->second.DispatchRpcResponseJson(deviceIndex, requestId, true, payload);
        }

        if (!requestId.empty())
        {
            return it->second.DispatchRpcResponseJson(deviceIndex, requestId, false, std::string(), "unsupported_topic", "unsupported RPC topic");
        }
    }

    // ydl.effect channel - send platform effect
    if (ch == "ydl.effect")
    {
        const std::string request = ioui::BytesToString(data, size);
        std::string effectType = ExtractJsonStringField(request, "effectType");
        // Parse isOpen from JSON (simple approach)
        bool isOpen = request.find("\"isOpen\":true") != std::string::npos;
        int intensity = 0;
        size_t intPos = request.find("\"intensity\":");
        if (intPos != std::string::npos)
        {
            intensity = std::atoi(request.substr(intPos + 12).c_str());
        }
        YDLDevice::Instance().SendPlatformEffect(effectType, isOpen, intensity);
        return 1;
    }

    // ydl.cylinder channel - send cylinder control
    if (ch == "ydl.cylinder")
    {
        const std::string request = ioui::BytesToString(data, size);
        // Parse HeightRatioList - simple manual parse
        std::vector<float> heights;
        size_t listPos = request.find("[");
        size_t listEnd = request.find("]");
        if (listPos != std::string::npos && listEnd != std::string::npos)
        {
            std::string listStr = request.substr(listPos + 1, listEnd - listPos - 1);
            std::istringstream iss(listStr);
            std::string token;
            while (std::getline(iss, token, ','))
            {
                // Remove whitespace and quotes
                token.erase(std::remove_if(token.begin(), token.end(), ::isspace), token.end());
                token.erase(std::remove(token.begin(), token.end(), '"'), token.end());
                if (!token.empty())
                    heights.push_back(std::stof(token));
            }
        }
        if (!heights.empty())
            YDLDevice::Instance().SendCylinder(heights);
        return 1;
    }

    // ydl.gamestate channel - send game state
    if (ch == "ydl.gamestate")
    {
        const std::string request = ioui::BytesToString(data, size);
        std::string state = ExtractJsonStringField(request, "state");
        if (!state.empty())
            YDLDevice::Instance().SendGameState(state);
        return 1;
    }

    return 0;
}

IOUI_API int IOUI_CALL SetPluginChannelDispatcher(uint8 deviceIndex, PluginChannelDispatcher dispatcher, void* userData)
{
    // 第一次注册即建立该实例的 channel binding。旧实现只 find 不 insert，
    // 导致 WritePluginChannel / 上行事件全部返回 0，RPC 看似存在但永远不可达。
    auto& binding = g_channelBindings[deviceIndex];
    return binding.SetDispatcher(dispatcher, userData);
}
