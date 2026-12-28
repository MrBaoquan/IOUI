#pragma once

#include <string>

struct DmxConfig
{
    std::string protocol = "simulator";
    std::string port = "COM3";
    int baud = 250000;
    int dataBits = 8;
    int stopBits = 2;
    std::string parity = "none";
    int universe = 0;
    int startSlot = 1;
    int outputCount = 96;
    int refreshHz = 30;
    int breakUs = 120;
    int mabUs = 12;
    std::string valueScale = "normalized";
    float gamma = 2.2f;
    float maxBrightness = 0.8f;
    bool blackoutOnClose = true;
    bool managedStart = false;
    std::string channelOrder = "rgb";
    std::string wiring = "row_major";
    int rows = 12;
    int cols = 8;
    std::string artnetTarget = "127.0.0.1";
    int artnetPort = 6454;
    int enttecBaud = 57600;
    int m220Baud = 9600;

    static DmxConfig Load(const std::string& path, int deviceIndex);
    std::string ToJson() const;
};
