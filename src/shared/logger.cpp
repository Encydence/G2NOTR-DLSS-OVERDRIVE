#include "shared/logger.h"

#include <Windows.h>
#include <share.h>
#include <chrono>
#include <ctime>

namespace g2dlss {

Logger& Logger::Instance() {
    static Logger instance;
    return instance;
}

Logger::~Logger() {
    Shutdown();
}

void Logger::Initialize(const std::wstring& logFilePath, const char* tag, LogLevel minLevel) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (file_) {
        std::fclose(file_);
        file_ = nullptr;
    }
    tag_ = tag ? tag : "G2DLSS";
    minLevel_ = minLevel;

    file_ = _wfsopen(logFilePath.c_str(), L"w", _SH_DENYNO);
    if (file_) {
        std::fprintf(file_, "============================================================\n");
        std::fprintf(file_, " G2NOTR-DLSS-OVERDRIVE [%s] Log Initialized\n", tag_.c_str());
        std::fprintf(file_, "============================================================\n");
        std::fflush(file_);
    }
}

void Logger::Shutdown() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (file_) {
        std::fflush(file_);
        std::fclose(file_);
        file_ = nullptr;
    }
}

void Logger::SetMinLevel(LogLevel level) {
    std::lock_guard<std::mutex> lock(mutex_);
    minLevel_ = level;
}

void Logger::Log(LogLevel level, const char* fmt, ...) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (level < minLevel_) {
        return;
    }

    const char* levelStr = "INFO";
    switch (level) {
        case LogLevel::Debug: levelStr = "DBG "; break;
        case LogLevel::Info:  levelStr = "INFO"; break;
        case LogLevel::Warn:  levelStr = "WARN"; break;
        case LogLevel::Error: levelStr = "ERR "; break;
    }

    SYSTEMTIME st{};
    GetLocalTime(&st);

    char msgBuf[2048]{};
    va_list args;
    va_start(args, fmt);
    std::vsnprintf(msgBuf, sizeof(msgBuf), fmt, args);
    va_end(args);

    char lineBuf[2200]{};
    std::snprintf(
        lineBuf,
        sizeof(lineBuf),
        "[%02u:%02u:%02u.%03u][%s][%s] %s\n",
        st.wHour,
        st.wMinute,
        st.wSecond,
        st.wMilliseconds,
        tag_.c_str(),
        levelStr,
        msgBuf);

    if (file_) {
        std::fputs(lineBuf, file_);
        std::fflush(file_);
    }
    OutputDebugStringA(lineBuf);
}

} // namespace g2dlss
