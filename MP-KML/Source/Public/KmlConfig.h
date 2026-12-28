/**
 * MP-KML 实例配置。
 *
 * 配置落点: <runtimeRoot>/Config/MP-KML/config.ini
 *   - [default] 为默认值
 *   - [device_N] 覆盖指定 deviceIndex
 *
 * 注意: mINI 只把行首分号当注释, 不要把注释写在 key 同一行,
 *       否则注释会被当成值的一部分。
 */
#pragma once

#include <cstdint>
#include <string>

namespace kml
{
    struct KmlConfig
    {
        // 连接
        std::string remoteIp = "127.0.0.1";
        uint16_t commandPort = 9601;
        std::string statusMode = "server";   // server | client
        uint16_t statusPort = 9600;
        std::string listenIp = "0.0.0.0";
        int connectTimeoutMs = 1000;
        int reconnectIntervalMs = 1000;
        int statusTimeoutMs = 1000;

        // 节拍
        int sendIntervalMs = 100;

        // 工程量限幅
        double limPitchDeg = 10.0;
        double limRollDeg = 10.0;
        double limZMm = 50.0;

        // 方向
        bool invertPitch = false;
        bool invertRoll = false;
        bool invertZ = false;

        // 复位
        bool resetOnOpen = true;
        double resetHomeMm[3] = { 50.0, 50.0, 50.0 };
        int resetTimeoutMs = 5000;

        // 反馈判定
        double homeToleranceMm = 1.0;
        double motionEpsilonMm = 0.2;
        int motionHoldMs = 300;
        bool requireStatusFeedback = true;

        // 观测
        bool emitIn = true;
        int stateEventHz = 2;

        // 调试
        bool enableDirectPosition = false;
        std::string closeAction = "none";    // none | level
    };

    /** 读取配置; 文件缺失或格式错误时保留默认值并返回 false (设备仍可打开)。 */
    bool LoadKmlConfig(uint8_t deviceIndex, KmlConfig* config);

    /** 配置文件绝对路径, 仅用于日志。 */
    std::string GetKmlConfigPath();
}
