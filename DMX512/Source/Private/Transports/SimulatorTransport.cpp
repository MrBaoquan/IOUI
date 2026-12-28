#include "SimulatorTransport.h"

#include <cstddef>

namespace
{
    std::uint32_t Fnv1a(const unsigned char* data, std::size_t size)
    {
        std::uint32_t hash = 2166136261u;
        for (std::size_t i = 0; i < size; ++i)
        {
            hash ^= data[i];
            hash *= 16777619u;
        }
        return hash;
    }
}

bool SimulatorTransport::Open(const DmxConfig& config, std::string& error)
{
    (void)config;
    error.clear();
    frameCount_ = 0;
    lastHash_ = 0;
    return true;
}

void SimulatorTransport::Close()
{
}

bool SimulatorTransport::SendFrame(const unsigned char* frame513, unsigned int size)
{
    if (!frame513 || size < 512)
        return false;
    ++frameCount_;
    lastHash_ = Fnv1a(frame513, size);
    return true;
}
