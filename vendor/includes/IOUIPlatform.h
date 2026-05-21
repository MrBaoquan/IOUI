#pragma once

#if defined(_WIN32)
#define IOUI_PLATFORM_WINDOWS 1
#else
#define IOUI_PLATFORM_WINDOWS 0
#endif

#if defined(__ANDROID__)
#define IOUI_PLATFORM_ANDROID 1
#else
#define IOUI_PLATFORM_ANDROID 0
#endif

#if IOUI_PLATFORM_WINDOWS
#define IOUI_CALL __stdcall
#if defined(IOUI_EXPORTS)
#define IOUI_API __declspec(dllexport)
#else
#define IOUI_API __declspec(dllimport)
#endif
#else
#define IOUI_CALL
#if defined(IOUI_EXPORTS) && (defined(__GNUC__) || defined(__clang__))
#define IOUI_API __attribute__((visibility("default")))
#else
#define IOUI_API
#endif
#endif