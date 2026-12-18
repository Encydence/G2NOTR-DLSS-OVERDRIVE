#pragma once

#include <cstdarg>
#include <mutex>
#include <string>
#include <cstdio>

namespace g2dlss {

enum class LogLevel {
    Debug = 0,
    Info  = 1,
    Warn  = 2,
    Error = 3
};

class Logger {
public:
    static Logger& Instance();

    void Initialize(const std::wstring& logFilePath, const char* tag, LogLevel minLevel = LogLevel::Info);
    void Shutdown();
    void SetMinLevel(LogLevel level);

    void Log(LogLevel level, const char* fmt, ...);

private:
    Logger() = default;
    ~Logger();

    std::mutex mutex_;
    FILE* file_ = nullptr;
    std::string tag_ = "G2DLSS";
    LogLevel minLevel_ = LogLevel::Info;
};

#define G2_LOG_DEBUG(...) ::g2dlss::Logger::Instance().Log(::g2dlss::LogLevel::Debug, __VA_ARGS__)
#define G2_LOG_INFO(...)  ::g2dlss::Logger::Instance().Log(::g2dlss::LogLevel::Info,  __VA_ARGS__)
#define G2_LOG_WARN(...)  ::g2dlss::Logger::Instance().Log(::g2dlss::LogLevel::Warn,  __VA_ARGS__)
#define G2_LOG_ERROR(...) ::g2dlss::Logger::Instance().Log(::g2dlss::LogLevel::Error, __VA_ARGS__)

} // namespace g2dlss
