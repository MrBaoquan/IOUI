#pragma once

#include <cstdint>
#include <string>
#include "../DmxTransport.h"

class SimulatorTransport final : public IDmxTransport
{
public:
    bool Open(const DmxConfig& config, std::string& error) override;
    void Close() override;
    bool SendFrame(const unsigned char* frame513, unsigned int size) override;
    const char* Name() const override { return "simulator"; }

    std::uint64_t FrameCount() const { return frameCount_; }
    std::uint32_t LastHash() const { return lastHash_; }

private:
    std::uint64_t frameCount_ = 0;
    std::uint32_t lastHash_ = 0;
};
