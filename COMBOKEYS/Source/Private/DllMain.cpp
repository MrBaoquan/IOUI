/** Copyright (c) 2018 Hefei And Technology Co.,Ltd
 *  Author: MrBaoquan
 *  CreateTime: 2018-5-16 10:38
 *  Email: mrma617@gmail.com
 */

#include <windows.h>
#include "Paths.hpp"
extern HINSTANCE DLL_INSTANCE = NULL;
BOOL WINAPI DllMain(
    _In_ HINSTANCE hinstDLL,
    _In_ DWORD     fdwReason,
    _In_ LPVOID    lpvReserved
)
{

	DevelopHelper::Paths::Instance().SetModule(hinstDLL);
    DLL_INSTANCE = hinstDLL;
    switch (fdwReason)
    {
    case DLL_PROCESS_ATTACH:
        {
            std::string dllPath = DevelopHelper::Paths::Instance().GetModuleDir() + "Core\\";
            SetDllDirectoryA(dllPath.data());
            OutputDebugStringA("============== Attched external dll COMBOKEYS for IODevice.dll ... ================ \n");
        }        
        break;
    case DLL_PROCESS_DETACH:
        // 不在这里做清理，因为可能会调用已卸载的系统 DLL
        // 清理应该在 CloseDevice 时完成
        OutputDebugStringA("============== Detached external dll COMBOKEYS for IODevice.dll ... ================ \n");
        break;
    case DLL_THREAD_ATTACH:
        break;
    case DLL_THREAD_DETACH:
        break;
    default:
        break;
    }
    return TRUE;
}