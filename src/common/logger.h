#pragma once

#include <string>
#include <windows.h>

namespace koma {

enum class LogLevel {
    Debug = 0,
    Info = 1,
    Warn = 2,
    Error = 3,
    Fatal = 4
};

class Logger {
public:
    // Initializes logger state and installs the crash dump handler.
    // When enabled == false, no log file is opened or written unless enabled later or on Fatal crash.
    static void Initialize(const std::wstring& app_tag, bool enabled = false);
    static void Shutdown();

    static void SetEnabled(bool enabled);
    static bool IsEnabled();

    static void Log(LogLevel level, const char* tag, const std::string& msg);
    static void LogFormat(LogLevel level, const char* tag, const char* fmt, ...);

    static std::wstring GetLogFilePath();
    static std::wstring GetLogDirectory();
};

#define KOMA_LOG_DEBUG(tag, ...) ::koma::Logger::LogFormat(::koma::LogLevel::Debug, tag, __VA_ARGS__)
#define KOMA_LOG_INFO(tag, ...)  ::koma::Logger::LogFormat(::koma::LogLevel::Info,  tag, __VA_ARGS__)
#define KOMA_LOG_WARN(tag, ...)  ::koma::Logger::LogFormat(::koma::LogLevel::Warn,  tag, __VA_ARGS__)
#define KOMA_LOG_ERROR(tag, ...) ::koma::Logger::LogFormat(::koma::LogLevel::Error, tag, __VA_ARGS__)
#define KOMA_LOG_FATAL(tag, ...) ::koma::Logger::LogFormat(::koma::LogLevel::Fatal, tag, __VA_ARGS__)

} // namespace koma
