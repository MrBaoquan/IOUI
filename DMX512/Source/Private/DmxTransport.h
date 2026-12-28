#pragma once

#include <string>
#include "DmxConfig.h"

class IDmxTransport
{
public:
    virtual ~IDmxTransport() = default;
    virtual bool Open(const DmxConfig& config, std::string& error) = 0;
    virtual void Close() = 0;
    virtual bool SendFrame(const unsigned char* frame513, unsigned int size) = 0;
    virtual const char* Name() const = 0;
    /// Local write receipts only; never a physical device acknowledgement.
    virtual std::string StatisticsJson() const { return "{}"; }

    /// true: 宿主必须按 refreshHz 持续重发（raw serial / simulator / artnet）。
    /// false: 适配器自身维持 DMX 刷新，仅在帧变化或低频保活时发送（Enttec USB Pro）。
    virtual bool ContinuousRefresh() const { return true; }
};
