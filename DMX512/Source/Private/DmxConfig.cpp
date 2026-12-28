#include "DmxConfig.h"

#include <algorithm>
#include <cctype>
#include <map>
#include <sstream>
#include <string>
#include "mINI/mini/ini.h"

namespace
{
    int ClampInt(int value, int low, int high)
    {
        return value < low ? low : (value > high ? high : value);
    }

    float ClampFloat(float value, float low, float high)
    {
        return value < low ? low : (value > high ? high : value);
    }

    int ReadInt(const std::map<std::string, std::string>& values, const char* key, int fallback)
    {
        auto it = values.find(key);
        if (it == values.end() || it->second.empty())
            return fallback;
        try { return std::stoi(it->second); }
        catch (...) { return fallback; }
    }

    float ReadFloat(const std::map<std::string, std::string>& values, const char* key, float fallback)
    {
        auto it = values.find(key);
        if (it == values.end() || it->second.empty())
            return fallback;
        try { return std::stof(it->second); }
        catch (...) { return fallback; }
    }

    bool ReadBool(const std::map<std::string, std::string>& values, const char* key, bool fallback)
    {
        auto it = values.find(key);
        if (it == values.end())
            return fallback;
        std::string value = it->second;
        std::transform(value.begin(), value.end(), value.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return value == "1" || value == "true" || value == "yes" || value == "on";
    }

    std::string ReadString(const std::map<std::string, std::string>& values, const char* key, const std::string& fallback)
    {
        auto it = values.find(key);
        return (it == values.end() || it->second.empty()) ? fallback : it->second;
    }

    void MergeSection(mINI::INIStructure& ini, const std::string& name, std::map<std::string, std::string>& out)
    {
        if (!ini.has(name))
            return;
        for (const auto& kv : ini[name])
            out[kv.first] = kv.second;
    }
}

DmxConfig DmxConfig::Load(const std::string& path, int deviceIndex)
{
    DmxConfig config;
    mINI::INIFile file(path);
    mINI::INIStructure ini;
    if (!file.read(ini))
        return config;

    std::map<std::string, std::string> values;
    MergeSection(ini, "default", values);
    MergeSection(ini, "dmx", values);
    MergeSection(ini, "device_" + std::to_string(deviceIndex), values);

    config.protocol = ReadString(values, "protocol", config.protocol);
    config.port = ReadString(values, "port", config.port);
    config.baud = ReadInt(values, "baud", config.baud);
    config.dataBits = ReadInt(values, "data_bits", config.dataBits);
    config.stopBits = ReadInt(values, "stop_bits", config.stopBits);
    config.parity = ReadString(values, "parity", config.parity);
    config.universe = ReadInt(values, "universe", config.universe);
    config.startSlot = ReadInt(values, "start_slot", config.startSlot);
    config.outputCount = ClampInt(ReadInt(values, "output_count", config.outputCount), 1, 255);
    config.refreshHz = ClampInt(ReadInt(values, "refresh_hz", config.refreshHz), 1, 44);
    config.breakUs = ReadInt(values, "break_us", config.breakUs);
    config.mabUs = ReadInt(values, "mab_us", config.mabUs);
    config.valueScale = ReadString(values, "value_scale", config.valueScale);
    config.gamma = ClampFloat(ReadFloat(values, "gamma", config.gamma), 0.1f, 4.0f);
    config.maxBrightness = ClampFloat(ReadFloat(values, "max_brightness", config.maxBrightness), 0.0f, 1.0f);
    config.blackoutOnClose = ReadBool(values, "blackout_on_close", config.blackoutOnClose);
    config.managedStart = ReadBool(values, "managed_start", config.managedStart);
    config.channelOrder = ReadString(values, "channel_order", config.channelOrder);
    config.wiring = ReadString(values, "wiring", config.wiring);
    config.rows = std::max(1, ReadInt(values, "rows", config.rows));
    config.cols = std::max(1, ReadInt(values, "cols", config.cols));
    config.artnetTarget = ReadString(values, "target_ip", config.artnetTarget);
    config.artnetPort = ReadInt(values, "artnet_port", config.artnetPort);
    config.enttecBaud = ReadInt(values, "enttec_baud", config.enttecBaud);
    config.m220Baud = ReadInt(values, "m220_baud", config.m220Baud);

    // 独立分组允许更直观的写法: [artnet] target_ip/port, [enttec] baud。
    // 不能并进 values，否则 [artnet] port 会覆盖串口 [dmx] port=COM3。
    std::map<std::string, std::string> artnetValues;
    MergeSection(ini, "artnet", artnetValues);
    config.artnetTarget = ReadString(artnetValues, "target_ip", config.artnetTarget);
    config.artnetPort = ReadInt(artnetValues, "port", config.artnetPort);
    config.artnetPort = ReadInt(artnetValues, "artnet_port", config.artnetPort);

    std::map<std::string, std::string> enttecValues;
    MergeSection(ini, "enttec", enttecValues);
    config.enttecBaud = ReadInt(enttecValues, "baud", config.enttecBaud);
    config.enttecBaud = ReadInt(enttecValues, "enttec_baud", config.enttecBaud);

    std::map<std::string, std::string> m220Values;
    MergeSection(ini, "m220", m220Values);
    config.m220Baud = ReadInt(m220Values, "baud", config.m220Baud);
    config.m220Baud = ReadInt(m220Values, "m220_baud", config.m220Baud);
    return config;
}

std::string DmxConfig::ToJson() const
{
    std::ostringstream json;
    json << "{\"protocol\":\"" << protocol << "\""
         << ",\"port\":\"" << port << "\""
         << ",\"baud\":" << baud
         << ",\"universe\":" << universe
         << ",\"startSlot\":" << startSlot
         << ",\"outputCount\":" << outputCount
         << ",\"refreshHz\":" << refreshHz
         << ",\"rows\":" << rows
         << ",\"cols\":" << cols
         << ",\"valueScale\":\"" << valueScale << "\""
         << ",\"maxBrightness\":" << maxBrightness
         << "}";
    return json.str();
}
