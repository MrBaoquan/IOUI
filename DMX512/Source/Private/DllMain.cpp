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
            SetDllDirectoryA(dllPath.data());
            OutputDebugStringA("============== Attached external dll DMX512 for IOToolkit ================ \n");
        }
        break;
    case DLL_PROCESS_DETACH:
        OutputDebugStringA("============== Detached external dll DMX512 for IOToolkit ================ \n");
        break;
    case DLL_THREAD_ATTACH:
    case DLL_THREAD_DETACH:
    default:
        break;
    }
    return TRUE;
}
