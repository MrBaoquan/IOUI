/** Copyright (c) 2018 Hefei And Technology Co.,Ltd
 *  Author: MrBaoquan
 *  CreateTime: 2018-8-9 8:56
 *  Email: mrma617@gmail.com
 */

#pragma once
#include <string>

#include "IOUIPlatform.h"

#if IOUI_PLATFORM_WINDOWS
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace DevelopHelper
{

#if IOUI_PLATFORM_WINDOWS
    using ModuleHandle = HMODULE;
#else
    using ModuleHandle = void *;
#endif

    class Paths
    {
    public:
        static Paths &Instance()
        {
            static Paths instance;
            return instance;
        }

        Paths &SetModule(ModuleHandle InModule)
        {
#if IOUI_PLATFORM_WINDOWS
            char *module_full_path = new char[MAX_PATH];
            GetModuleFileNameA(InModule, module_full_path, MAX_PATH);

            std::string full_path(module_full_path);
            if (module_full_path)
                delete[] module_full_path;

            SetFromFullPath(full_path, "\\");
#else
            (void)InModule;
#endif
            return *this;
        }

        Paths &SetRuntimeRoot(const std::string &InRuntimeRoot)
        {
            SetDirectoriesFromRoot(InRuntimeRoot);
            return *this;
        }
        const std::string &GetModuleDir() const { return module_dir; }
        const std::string &GetResourceDir() const { return resource_dir; }
        const std::string &GetConfigDir() const { return config_dir; }
        const std::string &GetLogDir() const { return log_dir; }

    private:
        Paths()
        {
#if IOUI_PLATFORM_WINDOWS
            char *module_full_path = new char[MAX_PATH];
            GetModuleFileNameA(NULL, module_full_path, MAX_PATH);

            std::string full_path(module_full_path);
            if (module_full_path)
                delete[] module_full_path;

            SetFromFullPath(full_path, "\\");
#else
            char module_full_path[4096] = {0};
            ssize_t length = readlink("/proc/self/exe", module_full_path, sizeof(module_full_path) - 1);
            SetFromFullPath(length > 0 ? std::string(module_full_path, static_cast<size_t>(length)) : std::string(), "/");
#endif
        }

        ~Paths() {};

        void SetFromFullPath(const std::string &full_path, const std::string &separator)
        {
            size_t pos = full_path.rfind(separator);
            SetDirectoriesFromRoot(pos == std::string::npos ? "." + separator : full_path.substr(0, pos + 1));
        }

        static char DirectorySeparator()
        {
#if IOUI_PLATFORM_WINDOWS
            return '\\';
#else
            return '/';
#endif
        }

        static std::string NormalizeBaseDir(std::string base)
        {
            if (!base.empty() && base.back() != '\\' && base.back() != '/')
            {
                base.push_back(DirectorySeparator());
            }
            return base;
        }

        static std::string AppendDir(const std::string &base, const char *child)
        {
            return base + child + DirectorySeparator();
        }

        void SetDirectoriesFromRoot(const std::string &root_path)
        {
            module_dir = NormalizeBaseDir(root_path);
            resource_dir = AppendDir(module_dir, "Resources");
            config_dir = AppendDir(module_dir, "Config");
            log_dir = AppendDir(module_dir, "Logs");
        }

        ModuleHandle hModule = nullptr;
        std::string module_dir;
        std::string resource_dir;
        std::string config_dir;
        std::string log_dir;
    };

}
