#include "DmxEngine.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cctype>
#include <cstring>
#include <sstream>

#include "Transports/ArtNetTransport.h"
#include "Transports/EnttecUsbProTransport.h"
#include "Transports/M220Transport.h"
#include "Transports/RawSerialTransport.h"
#include "Transports/SimulatorTransport.h"

namespace
{
    std::string ExtractString(const std::string& json, const char* field)
    {
        const std::string token = std::string("\"") + field + "\"";
        auto pos = json.find(token);
        if (pos == std::string::npos)
            return std::string();
        auto colon = json.find(':', pos + token.size());
        if (colon == std::string::npos)
            return std::string();
        auto first = json.find('"', colon + 1);
        if (first == std::string::npos)
            return std::string();
        auto second = json.find('"', first + 1);
        if (second == std::string::npos)
            return std::string();
        return json.substr(first + 1, second - first - 1);
    }

    int ExtractInt(const std::string& json, const char* field, int fallback)
    {
        const std::string token = std::string("\"") + field + "\"";
        auto pos = json.find(token);
        if (pos == std::string::npos)
            return fallback;
        auto colon = json.find(':', pos + token.size());
        if (colon == std::string::npos)
            return fallback;
        auto start = json.find_first_of("-0123456789", colon + 1);
        if (start == std::string::npos)
            return fallback;
        auto end = json.find_first_not_of("0123456789", start + 1);
        try { return std::stoi(json.substr(start, end - start)); }
        catch (...) { return fallback; }
    }

    bool ExtractBool(const std::string& json, const char* field, bool fallback)
    {
        const std::string token = std::string("\"") + field + "\"";
        auto pos = json.find(token);
        if (pos == std::string::npos)
            return fallback;
        auto colon = json.find(':', pos + token.size());
        if (colon == std::string::npos)
            return fallback;
        auto start = json.find_first_not_of(" \t\r\n", colon + 1);
        if (start == std::string::npos)
            return fallback;
        return json.compare(start, 4, "true") == 0;
    }

    int ClampInt(int value, int low, int high)
    {
        return value < low ? low : (value > high ? high : value);
    }

    float ClampFloat(float value, float low, float high)
    {
        return value < low ? low : (value > high ? high : value);
    }
}

DmxEngine::DmxEngine() = default;

DmxEngine::~DmxEngine()
{
    Close();
}

std::unique_ptr<IDmxTransport> DmxEngine::CreateTransport(std::string& error) const
{
    const std::string protocol = config_.protocol;
    if (protocol == "simulator" || protocol == "auto" || protocol.empty())
        return std::make_unique<SimulatorTransport>();
    if (protocol == "raw_serial" || protocol == "serial" || protocol == "raw")
        return std::make_unique<RawSerialTransport>();
    if (protocol == "enttec_usb_pro" || protocol == "enttec")
        return std::make_unique<EnttecUsbProTransport>();
    if (protocol == "artnet" || protocol == "art-net")
        return std::make_unique<ArtNetTransport>();
    if (protocol == "m220" || protocol == "m220_rs485" || protocol == "m-220")
        return std::make_unique<M220Transport>();

    error = "unknown transport: " + protocol;
    return nullptr;
}

bool DmxEngine::Open(const DmxConfig& config, std::string& error)
{
    return Open(config, error, nullptr);
}

bool DmxEngine::Open(const DmxConfig& config, std::string& error, std::unique_ptr<IDmxTransport> transport)
{
    Close();

    config_ = config;
    config_.outputCount = ClampInt(config_.outputCount, 1, 255);
    config_.refreshHz = ClampInt(config_.refreshHz, 1, 44);
    dof_.assign(config_.outputCount, 0.0f);
    ClearLocked();
    lastError_.clear();
    framesSent_ = 0;
    lastFps_ = 0;

    transport_ = transport ? std::move(transport) : CreateTransport(error);
    if (!transport_)
    {
        lastError_ = error;
        return false;
    }
    if (!transport_->Open(config_, error))
    {
        lastError_ = error;
        transport_.reset();
        return false;
    }

    {
        std::lock_guard<std::mutex> lock(mutex_);
        frame_[0] = 0;
        std::memset(frame_ + 1, 0, 512);
        std::memset(lastSent_, 0, sizeof(lastSent_));
        managed_ = config_.managedStart;
        enabled_ = !config_.managedStart;
        frameReady_ = false;
        sentSinceOpen_ = false;
        dirty_ = enabled_;
        running_.store(true);
        online_.store(true);
        fpsWindowStart_ = std::chrono::steady_clock::now();
        fpsWindowFrames_ = 0;
        worker_ = std::thread(&DmxEngine::SenderLoop, this);
    }
    return true;
}

void DmxEngine::Close()
{
    const bool wasRunning = running_.exchange(false);
    cv_.notify_all();
    if (worker_.joinable())
        worker_.join();

    if (transport_)
    {
        if (wasRunning && config_.blackoutOnClose && sentSinceOpen_)
        {
            unsigned char blackout[513] = {0};
            transport_->SendFrame(blackout, 513);
        }
        transport_->Close();
        transport_.reset();
    }
    online_.store(false);
}

void DmxEngine::SenderLoop()
{
    using clock = std::chrono::steady_clock;
    const auto interval = std::chrono::milliseconds(std::max(1, 1000 / std::max(1, config_.refreshHz)));
    IDmxTransport* transport = transport_.get();
    if (!transport)
    {
        running_.store(false);
        online_.store(false);
        return;
    }

    auto next = clock::now();
    auto lastKeepalive = clock::now();
    while (running_.load())
    {
        unsigned char snapshot[513];
        bool dirty = false;
        // Lock order: sendFence_ then mutex_. A completed transition drains any
        // in-flight send and prevents an old snapshot from starting afterwards.
        std::unique_lock<std::mutex> sendLock(sendFence_);
        bool enabled = false;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            enabled = enabled_;
            std::memcpy(snapshot, frame_, sizeof(snapshot));
            dirty = dirty_;
            if (enabled) dirty_ = false;
        }

        const auto now = clock::now();
        const bool keepalive = std::chrono::duration_cast<std::chrono::milliseconds>(now - lastKeepalive).count() >= 1000;
        if (enabled && (transport->ContinuousRefresh() || dirty || keepalive))
        {
            if (!transport->SendFrame(snapshot, 513))
            {
                std::lock_guard<std::mutex> lock(mutex_);
                lastError_ = std::string(transport->Name()) + " send failed";
                dirty_ = true; // 下一轮继续重试，避免 Enttec 变化发送模式吞掉失败帧
            }
            else
            {
                lastKeepalive = now;
                std::lock_guard<std::mutex> lock(mutex_);
                lastError_.clear();
                std::memcpy(lastSent_, snapshot, sizeof(lastSent_));
                ++framesSent_;
                sentSinceOpen_ = true;
                ++fpsWindowFrames_;
                auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(now - fpsWindowStart_).count();
                if (elapsed >= 1000)
                {
                    lastFps_ = static_cast<std::uint32_t>(fpsWindowFrames_ * 1000 / std::max<std::int64_t>(1, elapsed));
                    fpsWindowFrames_ = 0;
                    fpsWindowStart_ = now;
                }
            }
        }

        sendLock.unlock();
        next = clock::now() + interval;
        std::unique_lock<std::mutex> lock(mutex_);
        cv_.wait_until(lock, next, [this] { return !running_.load(); });
    }

    // Close() performs the final blackout and transport shutdown after join.
}

bool DmxEngine::BeginManaged()
{
    std::lock_guard<std::mutex> sendLock(sendFence_);
    std::lock_guard<std::mutex> lock(mutex_);
    if (!running_.load()) return false;
    managed_ = true; enabled_ = false; frameReady_ = false; dirty_ = false;
    std::memset(frame_, 0, sizeof(frame_));
    std::fill(dof_.begin(), dof_.end(), 0.0f);
    return true;
}

bool DmxEngine::EndManaged()
{
    return BeginManaged(); // Remain suspended until an explicit legacy resume.
}

bool DmxEngine::EnableManaged(bool enabled)
{
    std::lock_guard<std::mutex> sendLock(sendFence_);
    std::lock_guard<std::mutex> lock(mutex_);
    if (!running_.load() || !managed_ || (enabled && !frameReady_)) return false;
    enabled_ = enabled;
    dirty_ = enabled;
    cv_.notify_all();
    return true;
}

bool DmxEngine::ResumeLegacy()
{
    std::lock_guard<std::mutex> sendLock(sendFence_);
    std::lock_guard<std::mutex> lock(mutex_);
    if (!running_.load()) return false;
    managed_ = false; enabled_ = false; frameReady_ = false; dirty_ = false;
    std::memset(frame_, 0, sizeof(frame_));
    return true; // Fresh legacy input enables output; resume alone sends nothing.
}

bool DmxEngine::SendManagedAndDrain(const unsigned char* data, unsigned int size, bool close)
{
    if (!data || size != 513) return false;
    std::lock_guard<std::mutex> sendLock(sendFence_);
    unsigned char snapshot[513];
    IDmxTransport* transport;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!running_.load() || !managed_ || (!close && !enabled_)) return false;
        transport = transport_.get();
        if (!transport) return false;
        std::memcpy(snapshot, data, 513);
        // Disable periodic output before close, including on failure.
        if (close) { enabled_ = false; frameReady_ = false; }
        std::memcpy(frame_, snapshot, 513);
        dirty_ = false;
    }
    const bool sent = transport->SendFrame(snapshot, 513);
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (sent)
        {
            std::memcpy(lastSent_, snapshot, 513);
            ++framesSent_; sentSinceOpen_ = true;
            frameReady_ = !close;
            lastError_.clear();
        }
        else
        {
            enabled_ = false; frameReady_ = false;
            lastError_ = std::string(transport->Name()) + " managed drain failed";
        }
    }
    return sent; // Transport completion only, never physical device acknowledgement.
}

bool DmxEngine::SubmitFrame(const unsigned char* data, unsigned int size)
{
    if (!data || (size != 512 && size != 513))
        return false;

    std::lock_guard<std::mutex> lock(mutex_);
    if (size == 513)
        std::memcpy(frame_, data, 513);
    else
    {
        frame_[0] = 0;
        std::memcpy(frame_ + 1, data, 512);
    }
    dirty_ = true;
    frameReady_ = true;
    if (!managed_) enabled_ = true;
    cv_.notify_all();
    return true;
}

bool DmxEngine::SubmitTest(const std::string& json)
{
    if (ExtractBool(json, "blackout", false))
        return Blackout();

    const std::string pattern = ExtractString(json, "pattern");
    if (!pattern.empty())
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (managed_) return false;
        ApplyPatternLocked(pattern);
        enabled_ = true;
        dirty_ = true;
        cv_.notify_all();
        return true;
    }

    if (json.find("\"cell\"") != std::string::npos)
    {
        const int row = ExtractInt(json, "row", -1);
        const int col = ExtractInt(json, "col", -1);
        const int value = ExtractInt(json, "value", 0);
        std::lock_guard<std::mutex> lock(mutex_);
        if (managed_) return false;
        ApplyCellLocked(row, col, value);
        enabled_ = true;
        dirty_ = true;
        cv_.notify_all();
        return true;
    }

    return false;
}

bool DmxEngine::Blackout()
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (managed_) return false;
    frame_[0] = 0;
    std::memset(frame_ + 1, 0, 512);
    enabled_ = true;
    dirty_ = true;
    cv_.notify_all();
    return true;
}

bool DmxEngine::SetDof(const float* values, int count)
{
    if (!values || count <= 0)
        return false;
    std::lock_guard<std::mutex> lock(mutex_);
    if (managed_) return false;
    ApplyDofLocked(values, count);
    enabled_ = true;
    dirty_ = true;
    cv_.notify_all();
    return true;
}

void DmxEngine::ApplyDofLocked(const float* values, int count)
{
    const int n = std::min(count, static_cast<int>(dof_.size()));
    for (int i = 0; i < n; ++i)
    {
        const float raw = values[i];
        dof_[i] = raw;
        const float normalized = (config_.valueScale == "dmx255") ? raw / 255.0f : raw;
        const int slot = config_.startSlot - 1 + i;
        if (slot >= 0 && slot < 512)
            frame_[slot + 1] = ToByte(normalized);
    }
}

bool DmxEngine::GetDof(float* values, int count) const
{
    if (!values || count <= 0)
        return false;
    std::lock_guard<std::mutex> lock(mutex_);
    const int n = std::min(count, static_cast<int>(dof_.size()));
    for (int i = 0; i < n; ++i)
        values[i] = dof_[i];
    return true;
}

bool DmxEngine::GetDofShort(short* values, int count) const
{
    if (!values || count <= 0)
        return false;
    std::lock_guard<std::mutex> lock(mutex_);
    const int n = std::min(count, static_cast<int>(dof_.size()));
    for (int i = 0; i < n; ++i)
        values[i] = static_cast<short>(dof_[i]);
    return true;
}

bool DmxEngine::GetLastFrame(unsigned char* out, int capacity, int& size) const
{
    if (!out || capacity < 513)
        return false;
    std::lock_guard<std::mutex> lock(mutex_);
    std::memcpy(out, lastSent_, 513);
    size = 513;
    return true;
}

void DmxEngine::ClearLocked()
{
    frame_[0] = 0;
    std::memset(frame_ + 1, 0, 512);
    dirty_ = true;
}

void DmxEngine::ApplyPatternLocked(const std::string& pattern)
{
    frame_[0] = 0;
    std::memset(frame_ + 1, 0, 512);
    const int count = config_.outputCount;
    if (pattern == "all_on")
    {
        for (int i = 0; i < count; ++i)
        {
            const int slot = config_.startSlot - 1 + i;
            if (slot >= 0 && slot < 512)
                frame_[slot + 1] = 255;
        }
    }
    else if (pattern == "checker")
    {
        const int cols = std::max(1, config_.cols);
        for (int i = 0; i < count; ++i)
        {
            const int row = i / cols;
            const int col = i % cols;
            if (((row + col) & 1) == 0)
            {
                const int slot = config_.startSlot - 1 + i;
                if (slot >= 0 && slot < 512)
                    frame_[slot + 1] = 255;
            }
        }
    }
    else if (pattern == "gradient")
    {
        for (int i = 0; i < count; ++i)
        {
            const int slot = config_.startSlot - 1 + i;
            if (slot >= 0 && slot < 512)
                frame_[slot + 1] = static_cast<unsigned char>(count <= 1 ? 255 : (i * 255 / (count - 1)));
        }
    }
    else if (pattern == "walk")
    {
        const int index = static_cast<int>(framesSent_ % std::max(1, count));
        const int slot = config_.startSlot - 1 + index;
        if (slot >= 0 && slot < 512)
            frame_[slot + 1] = 255;
    }
}

void DmxEngine::ApplyCellLocked(int row, int col, int value)
{
    if (row < 0 || col < 0 || row >= config_.rows || col >= config_.cols)
        return;
    int index = row * config_.cols + col;
    if (config_.wiring == "column_major")
        index = col * config_.rows + row;
    else if (config_.wiring == "serpentine")
    {
        const int physicalCol = (row & 1) ? (config_.cols - 1 - col) : col;
        index = row * config_.cols + physicalCol;
    }

    if (index < 0 || index >= config_.outputCount)
        return;
    const int slot = config_.startSlot - 1 + index;
    if (slot >= 0 && slot < 512)
        frame_[slot + 1] = static_cast<unsigned char>(ClampInt(value, 0, 255));
}

unsigned char DmxEngine::ToByte(float value) const
{
    const float normalized = ClampFloat(value, 0.0f, 1.0f);
    const float shaped = std::pow(normalized, std::max(0.1f, config_.gamma));
    return static_cast<unsigned char>(std::lround(shaped * 255.0f * ClampFloat(config_.maxBrightness, 0.0f, 1.0f)));
}

std::string DmxEngine::StatusJson() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    std::ostringstream json;
    const std::string target = (config_.protocol == "artnet" || config_.protocol == "art-net")
        ? config_.artnetTarget + ":" + std::to_string(config_.artnetPort)
        : config_.port;

    json << "{\"online\":" << (online_.load() ? "true" : "false")
         << ",\"transport\":\"" << config_.protocol << "\""
         << ",\"port\":\"" << config_.port << "\""
         << ",\"target\":\"" << target << "\""
         << ",\"universe\":" << config_.universe
         << ",\"fps\":" << lastFps_
         << ",\"frames\":" << framesSent_
         << ",\"managed\":" << (managed_ ? "true" : "false")
         << ",\"enabled\":" << (enabled_ ? "true" : "false")
         << ",\"outputCount\":" << config_.outputCount
         << ",\"transport_statistics\":" << (transport_ ? transport_->StatisticsJson() : "{}")
         << ",\"lastError\":\"" << lastError_ << "\"}";
    return json.str();
}

std::string DmxEngine::CapabilitiesJson() const
{
    std::ostringstream json;
    json << "{\"plugin\":\"DMX512\",\"version\":1"
         << ",\"outputs\":" << config_.outputCount
         << ",\"transports\":[\"simulator\",\"raw_serial\",\"enttec_usb_pro\",\"artnet\",\"m220\"]"
         << ",\"managedOutputProtocol\":1"
         << ",\"config\":" << config_.ToJson()
         << ",\"channels\":["
         << "{\"name\":\"dmx.frame\",\"direction\":\"host_to_plugin\",\"contentType\":\"application/octet-stream\",\"mode\":\"stream\"},"
         << "{\"name\":\"dmx.test\",\"direction\":\"host_to_plugin\",\"contentType\":\"application/json\",\"mode\":\"request\"},"
         << "{\"name\":\"dmx.blackout\",\"direction\":\"host_to_plugin\",\"contentType\":\"application/octet-stream\",\"mode\":\"request\"},"
         << "{\"name\":\"dmx.status\",\"direction\":\"plugin_to_host\",\"contentType\":\"application/json\",\"mode\":\"event\"},"
         << "{\"name\":\"_capabilities\",\"direction\":\"bidirectional\",\"contentType\":\"application/json\",\"mode\":\"request\"}"
         << "]}";
    return json.str();
}
