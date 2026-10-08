/**
 * 插件调试辅助 (控制台工具)。
 *
 * 历史遗留: 这里原先把**函数定义**直接写在头文件里, 且用文件级 `static bool enable`
 * —— 被多个编译单元引入时既可能触发 ODR 冲突, 又会各自持有一份 `enable`,
 * 状态互相不一致。现全部改为 `inline` + 函数内 static, 多 TU 只有一份。
 *
 * 注意: 本文件只负责"有调试器/控制台时的可视化"。
 * 需要**落盘、可交付**的日志请用 IOUILog.hpp (`IOUI_LOGI/W/E`)。
 */
#pragma once

#include <stdio.h>
#include <string>
#include <stdlib.h>
#include <windows.h>
#include "Paths.hpp"

#include <fstream>

inline bool is_file_exist(const std::string &name)
{
    std::ifstream file(name);
    return file.good();
}

namespace DebugHelperDetail
{
    inline bool &Enable()
    {
        static bool enable = false;
        return enable;
    }
} // namespace DebugHelperDetail

inline void EnableConsoleDebug()
{
    std::string _path = DevelopHelper::Paths::Instance().GetModuleDir();

    // 判断是否存在 debug.log 文件，如果存在则删除
    std::string _logPath = _path + "\\debug.log";
    if (is_file_exist(_logPath))
    {
        DebugHelperDetail::Enable() = true;
        AllocConsole();
        freopen_s((FILE **)stdout, "CONOUT$", "w", stdout);
        freopen_s((FILE **)stderr, "CONOUT$", "w", stderr);
    }
    else
    {
        DebugHelperDetail::Enable() = false;
    }
}

inline void DisableConsoleDebug()
{
    if (!DebugHelperDetail::Enable())
    {
        return;
    }
    fclose(stdout);
    fclose(stderr);
    FreeConsole();
}

inline void ClearConsole()
{
    if (!DebugHelperDetail::Enable())
    {
        return;
    }
    system("cls");
}

// 将输入的数字构造成Button_xxx字符, 当num小于100时, 前面补0
inline std::string ButtonName(std::string prefix, int num)
{
    if (num < 10)
    {
        prefix += "0";
    }
    prefix += std::to_string(num);
    return prefix;
}

inline void PrintDIData(unsigned char *DIData, int size)
{
    if (!DebugHelperDetail::Enable())
    {
        return;
    }
    for (int i = 0; i < size; i++)
    {
        auto _buttonName = ButtonName("Button_", i);
        if (i % 8 == 0)
        {
            printf("\n");
        }
        printf("%s:%d  ", _buttonName.c_str(), DIData[i]);
    }
}

inline void PrintAIData(short *DIData, int size)
{
    if (!DebugHelperDetail::Enable())
    {
        return;
    }
    for (int i = 0; i < size; i++)
    {
        auto _buttonName = ButtonName("Axis_", i);
        if (i % 8 == 0)
        {
            printf("\n");
        }
        printf("%s:%d  ", _buttonName.c_str(), DIData[i]);
    }
}

inline void PrintLine()
{
    if (!DebugHelperDetail::Enable())
    {
        return;
    }
    printf("\r\n");
}
