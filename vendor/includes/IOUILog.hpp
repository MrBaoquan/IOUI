/**
 * IOUI 插件统一日志 (C++17, header-only)。
 *
 * 为什么需要: 此前插件只用 OutputDebugStringA —— 未附加调试器时**完全不可见**;
 * 部分插件用 cout/printf, 但 DLL 没有控制台, 输出直接丢弃。
 * 现场遇到"设备不响应"时无法看到插件报了点什么, 只能盲试。
 *
 * 设计要点:
 *   · 落点 = <LogDir>/<PluginName>.log, 与宿主日志(IODevice.log)同目录, 便于一起取证;
 *     每插件一份文件, 避免多插件并发写同一文件互相穿插。
 *   · 线程安全 (插件普遍有 接收/心跳/节流 多线程)。
 *   · 每行 flush —— 崩溃前最后几条不能丢。
 *   · 体积封顶 8MB, 超限截断重写, 长期运行不无限增长。
 *   · 同时 OutputDebugStringA, 有调试器时保持原体验。
 *   · 日志失败一律吞掉, 绝不影响设备逻辑。
 *   · 级别可用环境变量 IOUI_LOG_LEVEL (debug|info|warn|error|off) 现场调整, 无需重编译。
 *
 * 全部为 inline 函数 + 函数内 static: 多个编译单元引入也只有一份状态,
 * 不会像旧的 Debug.hpp 那样每个 TU 一份 (ODR/状态不一致)。
 */
#pragma once

#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <atomic>
#include <fstream>
#include <mutex>
#include <string>

#include "Paths.hpp"

#if IOUI_PLATFORM_WINDOWS
// 本头会拉入 <windows.h>。若未定义 LEAN_AND_MEAN, windows.h 会带入**旧版 winsock.h**,
// 之后任何使用 boost/asio (需要新版 winsock2.h) 的编译单元都会报
// "#error: WinSock.h has already been included"。
// 因此这里先做防御性定义 —— 只要本头先于 boost 出现也不会破坏对方。
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#if !IOUI_PLATFORM_WINDOWS
// POSIX 大小写不敏感比较: MSVC 的 _stricmp 在 Clang/GCC (Android) 上不存在,
// 用 strcasecmp 映射, 保持调用点不变。
#include <strings.h>
#ifndef _stricmp
#define _stricmp strcasecmp
#endif
#endif

namespace IOUI
{
    enum class LogLevel
    {
        Debug = 0,
        Info = 1,
        Warn = 2,
        Error = 3,
        Off = 4,
    };

    class Log
    {
    public:
        /// 初始化 (幂等)。应在插件 OpenDevice / Initialize 时调用一次。
        static void Init(const char *pluginName)
        {
            std::lock_guard<std::mutex> lk(Mutex());
            if (Initialized())
                return;
            Name() = (pluginName && *pluginName) ? pluginName : "IOUI";
            Level() = ParseLevel(EnvLevel());
#if IOUI_PLATFORM_WINDOWS
            EnsureDir(LogDir());
#endif
            Initialized() = true;
        }

        /// 写一行日志 (供宏调用)。
        static void Write(LogLevel level, const char *file, int line, const char *fmt, ...)
        {
            if (level < Level() || Level() >= LogLevel::Off)
                return;

            char msg[1024];
            va_list ap;
            va_start(ap, fmt);
            vsnprintf(msg, sizeof(msg), fmt, ap);
            va_end(ap);

            char ts[40];
            NowStamp(ts, sizeof(ts));

            const char *lvl = LevelName(level);
            const char *shortFile = ShortName(file);

            char lineBuf[1200];
            snprintf(lineBuf, sizeof(lineBuf), "%s [%-5s] [%s] %s (%s:%d)\n", ts, lvl,
                     Name().c_str(), msg, shortFile, line);

#if IOUI_PLATFORM_WINDOWS
            OutputDebugStringA(lineBuf);
#endif

            std::lock_guard<std::mutex> lk(Mutex());
            try
            {
                const std::string path = LogPath();
                if (path.empty())
                    return;

                // 体积封顶: 超限则截断重写 (避免长期运行无限增长)
                if (BytesWritten() > MaxBytes)
                {
                    std::ofstream trunc(path, std::ios::trunc);
                    BytesWritten() = 0;
                }

                std::ofstream ofs(path, std::ios::app);
                if (!ofs.is_open())
                    return;
                ofs << lineBuf << std::flush;
                BytesWritten() += static_cast<long long>(std::strlen(lineBuf));
            }
            catch (...)
            {
                /* 日志失败不得影响设备逻辑 */
            }
        }

        /// 当前落盘路径 (便于宿主/工具展示; 未初始化时为空)。
        static std::string CurrentFile()
        {
            return Initialized() ? LogPath() : std::string();
        }

        static bool Enabled(LogLevel level) { return level >= Level() && Level() < LogLevel::Off; }

    private:
        static constexpr long long MaxBytes = 8LL * 1024 * 1024;

        // ---- 全局唯一状态 (函数内 static, 多 TU 共享) ----
        static std::mutex &Mutex()
        {
            static std::mutex m;
            return m;
        }
        static std::string &Name()
        {
            static std::string s = "IOUI";
            return s;
        }
        static LogLevel &Level()
        {
            static LogLevel l = LogLevel::Info;
            return l;
        }
        static bool &Initialized()
        {
            static bool b = false;
            return b;
        }
        static long long &BytesWritten()
        {
            static long long n = 0;
            return n;
        }

        static const char *EnvLevel()
        {
            static char buf[32] = {0};
#if IOUI_PLATFORM_WINDOWS
            DWORD n = GetEnvironmentVariableA("IOUI_LOG_LEVEL", buf, sizeof(buf));
            return n > 0 ? buf : nullptr;
#else
            const char *v = getenv("IOUI_LOG_LEVEL");
            if (v)
            {
                strncpy(buf, v, sizeof(buf) - 1);
                return buf;
            }
            return nullptr;
#endif
        }

        static LogLevel ParseLevel(const char *s)
        {
            if (!s || !*s)
                return LogLevel::Info;
            if (_stricmp(s, "debug") == 0)
                return LogLevel::Debug;
            if (_stricmp(s, "warn") == 0 || _stricmp(s, "warning") == 0)
                return LogLevel::Warn;
            if (_stricmp(s, "error") == 0)
                return LogLevel::Error;
            if (_stricmp(s, "off") == 0)
                return LogLevel::Off;
            return LogLevel::Info;
        }

        static const char *LevelName(LogLevel l)
        {
            switch (l)
            {
            case LogLevel::Debug:
                return "DEBUG";
            case LogLevel::Warn:
                return "WARN";
            case LogLevel::Error:
                return "ERROR";
            default:
                return "INFO";
            }
        }

        static const char *ShortName(const char *path)
        {
            if (!path)
                return "?";
            const char *p = strrchr(path, '\\');
            const char *q = strrchr(path, '/');
            const char *last = p > q ? p : q;
            return last ? last + 1 : path;
        }

        static void NowStamp(char *out, size_t n)
        {
            std::time_t t = std::time(nullptr);
            std::tm tmv{};
#if IOUI_PLATFORM_WINDOWS
            localtime_s(&tmv, &t);
#else
            localtime_r(&t, &tmv);
#endif
            char base[32] = {0};
            std::strftime(base, sizeof(base), "%Y-%m-%d %H:%M:%S", &tmv);
#if IOUI_PLATFORM_WINDOWS
            SYSTEMTIME st;
            GetLocalTime(&st);
            snprintf(out, n, "%s.%03u", base, static_cast<unsigned>(st.wMilliseconds));
#else
            snprintf(out, n, "%s.000", base);
#endif
        }

        static std::string LogDir()
        {
            try
            {
                return DevelopHelper::Paths::Instance().GetLogDir();
            }
            catch (...)
            {
                return std::string();
            }
        }

        static std::string LogPath()
        {
            const std::string dir = LogDir();
            if (dir.empty())
                return std::string();
            return dir + Name() + ".log";
        }

#if IOUI_PLATFORM_WINDOWS
        static void EnsureDir(const std::string &dir)
        {
            if (dir.empty())
                return;
            // 逐级创建 (LogDir 可能尚不存在)
            std::string cur;
            for (size_t i = 0; i < dir.size(); ++i)
            {
                cur += dir[i];
                if (dir[i] == '\\' || dir[i] == '/')
                {
                    if (cur.size() > 1)
                        CreateDirectoryA(cur.c_str(), nullptr);
                }
            }
            CreateDirectoryA(dir.c_str(), nullptr);
        }
#endif
    };
} // namespace IOUI

// ---- 便捷宏 ----
#define IOUI_LOGD(...) ::IOUI::Log::Write(::IOUI::LogLevel::Debug, __FILE__, __LINE__, __VA_ARGS__)
#define IOUI_LOGI(...) ::IOUI::Log::Write(::IOUI::LogLevel::Info, __FILE__, __LINE__, __VA_ARGS__)
#define IOUI_LOGW(...) ::IOUI::Log::Write(::IOUI::LogLevel::Warn, __FILE__, __LINE__, __VA_ARGS__)
#define IOUI_LOGE(...) ::IOUI::Log::Write(::IOUI::LogLevel::Error, __FILE__, __LINE__, __VA_ARGS__)
