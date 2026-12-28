#include <windows.h>
#include <chrono>
#include <cstring>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

#include "IOUI.h"

namespace
{
    std::string g_statusEvent;
    std::string g_capabilities;
    std::string g_rpcResponse;

    using InitializeFn = DeviceInfo*(__stdcall*)();
    using SetRootFn = int(__stdcall*)(const char*);
    using OpenFn = int(__stdcall*)(uint8);
    using CloseFn = int(__stdcall*)(uint8);
    using SetDispatcherFn = int(__stdcall*)(uint8, PluginChannelDispatcher, void*);
    using WriteChannelFn = int(__stdcall*)(uint8, const char*, const BYTE*, unsigned int);
    using SetDofFn = int(__stdcall*)(uint8, float*);
    using GetDofFn = int(__stdcall*)(uint8, float*);
    using GetLastFrameFn = int(__stdcall*)(uint8, BYTE*, int, int*);

    void __stdcall OnPluginChannel(
        uint8 deviceIndex,
        const char* channelName,
        const BYTE* data,
        unsigned int size,
        void* userData)
    {
        (void)deviceIndex;
        (void)userData;
        if (!channelName || !data || size == 0)
            return;
        const std::string channel(channelName);
        const std::string payload(reinterpret_cast<const char*>(data), size);
        if (channel == "_capabilities")
        {
            g_capabilities = payload;
            return;
        }
        if (channel == "_rpc.res")
        {
            g_rpcResponse = payload;
            return;
        }
        if (channel != "_event")
            return;
        if (payload.find("dmx.status") != std::string::npos)
            g_statusEvent = payload;
    }

    template <typename T>
    T Load(HMODULE module, const char* name)
    {
        return reinterpret_cast<T>(GetProcAddress(module, name));
    }

    int Fail(const char* message)
    {
        std::cerr << "FAIL: " << message << std::endl;
        return 1;
    }

    int WriteText(WriteChannelFn write, const char* channel, const std::string& text)
    {
        return write(
            0,
            channel,
            reinterpret_cast<const BYTE*>(text.data()),
            static_cast<unsigned int>(text.size()));
    }

    bool AllZero(const BYTE* frame, int size)
    {
        for (int i = 0; i < size; ++i)
        {
            if (frame[i] != 0)
                return false;
        }
        return true;
    }
}

int main(int argc, char** argv)
{
    if (argc != 3) {
        std::cerr << "Usage: Dmx512SmokeTest <plugin-dll> <runtime-root>\n";
        return 2;
    }
    const char* kDllPath = argv[1];
    const char* kRuntimeRoot = argv[2];
    SetConsoleOutputCP(CP_UTF8);

    HMODULE module = LoadLibraryA(kDllPath);
    if (!module)
        return Fail("LoadLibrary failed");

    auto initialize = Load<InitializeFn>(module, "Initialize");
    auto setRoot = Load<SetRootFn>(module, "SetPluginRuntimeRoot");
    auto open = Load<OpenFn>(module, "OpenDevice");
    auto close = Load<CloseFn>(module, "CloseDevice");
    auto setDispatcher = Load<SetDispatcherFn>(module, "SetPluginChannelDispatcher");
    auto write = Load<WriteChannelFn>(module, "WritePluginChannel");
    auto setDof = Load<SetDofFn>(module, "SetDeviceDOF");
    auto getDof = Load<GetDofFn>(module, "GetDeviceDOF");
    auto getLastFrame = Load<GetLastFrameFn>(module, "Dmx512GetLastFrame");

    if (!initialize || !setRoot || !open || !close || !setDispatcher ||
        !write || !setDof || !getDof || !getLastFrame)
        return Fail("required export missing");

    if (!setRoot(kRuntimeRoot))
        return Fail("SetPluginRuntimeRoot failed");

    DeviceInfo* info = initialize();
    if (!info)
        return Fail("Initialize returned null");
    if (info->OutputCount != 96)
        return Fail("OutputCount != 96");

    if (!open(0))
        return Fail("OpenDevice failed");
    if (!setDispatcher(0, &OnPluginChannel, nullptr))
        return Fail("SetPluginChannelDispatcher failed");

    if (!WriteText(write, "dmx.status", "{}"))
        return Fail("dmx.status dispatch failed");

    if (g_statusEvent.find("online") == std::string::npos)
        return Fail("dmx.status event not received");

    if (!WriteText(write, "_capabilities", ""))
        return Fail("_capabilities dispatch failed");
    if (g_capabilities.find("\"plugin\":\"DMX512\"") == std::string::npos)
        return Fail("_capabilities payload missing");

    if (!WriteText(write, "_rpc.req", "{\"requestId\":\"smoke1\",\"topic\":\"dmx.status\"}"))
        return Fail("_rpc.req dispatch failed");
    if (g_rpcResponse.find("\"requestId\":\"smoke1\"") == std::string::npos ||
        g_rpcResponse.find("\"ok\":true") == std::string::npos)
        return Fail("_rpc.res payload missing");

    if (!WriteText(write, "dmx.test", "{\"pattern\":\"checker\"}"))
        return Fail("dmx.test checker failed");
    std::this_thread::sleep_for(std::chrono::milliseconds(150));

    BYTE frame[513];
    int frameSize = 0;
    if (!getLastFrame(0, frame, 513, &frameSize))
        return Fail("GetLastFrame failed");
    if (frameSize != 513)
        return Fail("frame size != 513");
    if (frame[0] != 0)
        return Fail("start code != 0");
    int lit = 0;
    for (int i = 1; i < 513; ++i)
        lit += frame[i] != 0;
    if (lit == 0)
        return Fail("checker produced empty frame");

    BYTE raw[513] = {0};
    raw[1] = 123;
    raw[2] = 45;
    if (!write(0, "dmx.frame", raw, 513))
        return Fail("dmx.frame failed");
    std::this_thread::sleep_for(std::chrono::milliseconds(150));
    if (!getLastFrame(0, frame, 513, &frameSize))
        return Fail("GetLastFrame after raw failed");
    if (frame[1] != 123 || frame[2] != 45)
        return Fail("dmx.frame was not transmitted");

    if (!WriteText(write, "dmx.blackout", ""))
        return Fail("dmx.blackout failed");
    std::this_thread::sleep_for(std::chrono::milliseconds(150));
    if (!getLastFrame(0, frame, 513, &frameSize))
        return Fail("GetLastFrame after blackout failed");
    if (!AllZero(frame, 513))
        return Fail("blackout frame not zero");

    float dof[96];
    for (int i = 0; i < 96; ++i)
        dof[i] = 0.5f;
    if (!setDof(0, dof))
        return Fail("SetDeviceDOF failed");
    float readback[96] = {0};
    if (!getDof(0, readback))
        return Fail("GetDeviceDOF failed");
    if (readback[0] < 0.49f || readback[0] > 0.51f)
        return Fail("DOF readback mismatch");

    close(0);
    FreeLibrary(module);
    std::cout << "PASS: DMX512 IOUI ABI smoke test" << std::endl;
    return 0;
}
