#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include "KmlConfig.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <sstream>
#include <vector>

#include "IOUILog.hpp"
#include "KmlProtocol.h"
#include "Paths.hpp"
#include "mINI/mini/ini.h"

namespace
{
    std::string ToLowerAscii(const std::string& value)
    {
        std::string result = value;
        for (char& ch : result)
        {
            ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        }
        return result;
    }

    class ConfigReader
    {
    public:
        ConfigReader(const mINI::INIStructure& ini, const std::string& defaultSection, const std::string& deviceSection)
            : ini_(ini)
            , defaultSection_(defaultSection)
            , deviceSection_(deviceSection)
        {
        }

        bool Has(const char* key) const
        {
            return (ini_.has(deviceSection_) && ini_.get(deviceSection_).has(key))
                || (ini_.has(defaultSection_) && ini_.get(defaultSection_).has(key));
        }

        std::string GetString(const char* key, const std::string& fallback) const
        {
            if (ini_.has(deviceSection_) && ini_.get(deviceSection_).has(key))
            {
                return ini_.get(deviceSection_).get(key);
            }
            if (ini_.has(defaultSection_) && ini_.get(defaultSection_).has(key))
            {
                return ini_.get(defaultSection_).get(key);
            }
            return fallback;
        }

        int GetInt(const char* key, int fallback, int minValue, int maxValue) const
        {
            if (!Has(key))
            {
                return fallback;
            }

            const std::string raw = GetString(key, std::string());
            char* end = nullptr;
            const long parsed = std::strtol(raw.c_str(), &end, 10);
            if (end == raw.c_str() || (end && *end != '\0'))
            {
                IOUI_LOGW("MP-KML config: %s=%s is not an integer, fallback=%d", key, raw.c_str(), fallback);
                return fallback;
            }

            const int clamped = std::max(minValue, std::min(maxValue, static_cast<int>(parsed)));
            if (clamped != static_cast<int>(parsed))
            {
                IOUI_LOGW("MP-KML config: %s=%d out of [%d,%d], clamped=%d", key, static_cast<int>(parsed), minValue, maxValue, clamped);
            }
            return clamped;
        }

        double GetDouble(const char* key, double fallback, double minValue, double maxValue) const
        {
            if (!Has(key))
            {
                return fallback;
            }

            const std::string raw = GetString(key, std::string());
            double parsed = 0.0;
            if (!kml::TryParseDecimal(raw, &parsed))
            {
                IOUI_LOGW("MP-KML config: %s=%s is not a decimal, fallback=%.3f", key, raw.c_str(), fallback);
                return fallback;
            }

            const double clamped = std::max(minValue, std::min(maxValue, parsed));
            if (clamped != parsed)
            {
                IOUI_LOGW("MP-KML config: %s=%.3f out of [%.3f,%.3f], clamped=%.3f", key, parsed, minValue, maxValue, clamped);
            }
            return clamped;
        }

        bool GetBool(const char* key, bool fallback) const
        {
            if (!Has(key))
            {
                return fallback;
            }

            const std::string raw = ToLowerAscii(GetString(key, std::string()));
            if (raw == "1" || raw == "true" || raw == "yes" || raw == "on")
            {
                return true;
            }
            if (raw == "0" || raw == "false" || raw == "no" || raw == "off")
            {
                return false;
            }
            IOUI_LOGW("MP-KML config: %s=%s is not a boolean, fallback=%d", key, raw.c_str(), fallback ? 1 : 0);
            return fallback;
        }

    private:
        const mINI::INIStructure& ini_;
        std::string defaultSection_;
        std::string deviceSection_;
    };

    bool ParseHome(const std::string& raw, double out[3])
    {
        double values[3] = { 0.0, 0.0, 0.0 };
        std::stringstream stream(raw);
        std::string token;
        int index = 0;
        while (std::getline(stream, token, ','))
        {
            if (index >= 3)
            {
                return false;
            }
            if (!kml::TryParseDecimal(token, &values[index]))
            {
                return false;
            }
            ++index;
        }
        if (index != 3)
        {
            return false;
        }
        for (int i = 0; i < 3; ++i)
        {
            values[i] = std::max(0.0, std::min(100.0, values[i]));
        }
        out[0] = values[0];
        out[1] = values[1];
        out[2] = values[2];
        return true;
    }
}

namespace kml
{
    std::string GetKmlConfigPath()
    {
        return DevelopHelper::Paths::Instance().GetConfigDir() + "MP-KML/config.ini";
    }

    bool LoadKmlConfig(uint8_t deviceIndex, KmlConfig* config)
    {
        if (!config)
        {
            return false;
        }

        *config = KmlConfig();

        const std::string path = GetKmlConfigPath();
        mINI::INIFile file(path);
        mINI::INIStructure ini;
        if (!file.read(ini))
        {
            IOUI_LOGW("MP-KML config not found: %s (using defaults)", path.c_str());
            return false;
        }

        const std::string defaultSection = "default";
        const std::string deviceSection = "device_" + std::to_string(static_cast<unsigned>(deviceIndex));
        ConfigReader reader(ini, defaultSection, deviceSection);

        config->remoteIp = reader.GetString("remote_ip", config->remoteIp);
        config->commandPort = static_cast<uint16_t>(reader.GetInt("command_port", config->commandPort, 1, 65535));
        config->statusMode = ToLowerAscii(reader.GetString("status_mode", config->statusMode));
        if (config->statusMode != "server" && config->statusMode != "client")
        {
            IOUI_LOGW("MP-KML config: status_mode=%s is invalid, fallback=server", config->statusMode.c_str());
            config->statusMode = "server";
        }
        config->statusPort = static_cast<uint16_t>(reader.GetInt("status_port", config->statusPort, 1, 65535));
        config->listenIp = reader.GetString("listen_ip", config->listenIp);
        config->connectTimeoutMs = reader.GetInt("connect_timeout_ms", config->connectTimeoutMs, 50, 30000);
        config->reconnectIntervalMs = reader.GetInt("reconnect_interval_ms", config->reconnectIntervalMs, 50, 60000);
        config->statusTimeoutMs = reader.GetInt("status_timeout_ms", config->statusTimeoutMs, 100, 60000);
        config->sendIntervalMs = reader.GetInt("send_interval_ms", config->sendIntervalMs, 20, 1000);

        config->limPitchDeg = reader.GetDouble("lim_pitch", config->limPitchDeg, 0.1, 90.0);
        config->limRollDeg = reader.GetDouble("lim_roll", config->limRollDeg, 0.1, 90.0);
        config->limZMm = reader.GetDouble("lim_z", config->limZMm, 0.1, 100.0);

        config->invertPitch = reader.GetBool("invert_pitch", config->invertPitch);
        config->invertRoll = reader.GetBool("invert_roll", config->invertRoll);
        config->invertZ = reader.GetBool("invert_z", config->invertZ);

        config->resetOnOpen = reader.GetBool("reset_on_open", config->resetOnOpen);
        if (reader.Has("reset_home"))
        {
            const std::string rawHome = reader.GetString("reset_home", std::string());
            if (!ParseHome(rawHome, config->resetHomeMm))
            {
                IOUI_LOGW("MP-KML config: reset_home=%s is invalid, fallback=50,50,50", rawHome.c_str());
                config->resetHomeMm[0] = 50.0;
                config->resetHomeMm[1] = 50.0;
                config->resetHomeMm[2] = 50.0;
            }
        }
        config->resetTimeoutMs = reader.GetInt("reset_timeout_ms", config->resetTimeoutMs, 100, 60000);

        config->homeToleranceMm = reader.GetDouble("home_tolerance_mm", config->homeToleranceMm, 0.05, 20.0);
        config->motionEpsilonMm = reader.GetDouble("motion_epsilon_mm", config->motionEpsilonMm, 0.01, 20.0);
        config->motionHoldMs = reader.GetInt("motion_hold_ms", config->motionHoldMs, 0, 5000);
        config->requireStatusFeedback = reader.GetBool("require_status_feedback", config->requireStatusFeedback);

        config->emitIn = reader.GetBool("emit_in", config->emitIn);
        config->stateEventHz = reader.GetInt("state_event_hz", config->stateEventHz, 1, 10);

        config->enableDirectPosition = reader.GetBool("enable_direct_position", config->enableDirectPosition);
        config->closeAction = ToLowerAscii(reader.GetString("close_action", config->closeAction));
        if (config->closeAction != "none" && config->closeAction != "level")
        {
            IOUI_LOGW("MP-KML config: close_action=%s is invalid, fallback=none", config->closeAction.c_str());
            config->closeAction = "none";
        }

        IOUI_LOGI(
            "MP-KML[%u] config: %s remote=%s:%u status=%s:%u limits=(%.2f,%.2f,%.1f) reset_on_open=%d",
            static_cast<unsigned>(deviceIndex),
            path.c_str(),
            config->remoteIp.c_str(),
            static_cast<unsigned>(config->commandPort),
            config->statusMode.c_str(),
            static_cast<unsigned>(config->statusPort),
            config->limPitchDeg,
            config->limRollDeg,
            config->limZMm,
            config->resetOnOpen ? 1 : 0);

        return true;
    }
}
