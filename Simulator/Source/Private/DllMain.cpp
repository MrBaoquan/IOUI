/** Copyright (c) 2018 Hefei And Technology Co.,Ltd
 *  Author: MrBaoquan
 *  CreateTime: 2018-5-16 10:38
 *  Email: mrma617@gmail.com
 */

#include <windows.h>
#include "Paths.hpp"

BOOL WINAPI DllMain(
    _In_ HINSTANCE hinstDLL,
    _In_ DWORD     fdwReason,
    _In_ LPVOID    lpvReserved
)
{
    switch (fdwReason)
    {
    case DLL_PROCESS_ATTACH:
        {
            DevelopHelper::Paths::Instance().SetModule(hinstDLL);
            std::string dllPath = DevelopHelper::Paths::Instance().GetModuleDir() + "Core\\";
            std::wstring wideDllPath(dllPath.begin(), dllPath.end());
            SetDllDirectoryA(dllPath.data());
            AddDllDirectory(wideDllPath.data());
            OutputDebugStringA("============== Attached external dll Simulator for IODevice.dll ... ================ \n");
        }
        break;
    case DLL_PROCESS_DETACH:
        OutputDebugStringA("============== Detached external dll Simulator for IODevice.dll ... ================ \n");
        break;
    case DLL_THREAD_ATTACH:
    case DLL_THREAD_DETACH:
    default:
        break;
    }

    return TRUE;
}
