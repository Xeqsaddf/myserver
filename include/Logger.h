#pragma once

enum class LogLevel {
    kInfo,
    kWarning,
    kError
};

// asynchronous logging: callers format and enqueue, a dedicated thread writes the file
class Logger {
public:
    // write one log entry
    // format is a printf-style format string followed by variadic arguments
    static void logMessage(LogLevel level, const char* format, ...);
};

#define LOG_INFO(...) Logger::logMessage(LogLevel::kInfo, __VA_ARGS__)
#define LOG_WARNING(...) Logger::logMessage(LogLevel::kWarning, __VA_ARGS__)
#define LOG_ERROR(...) Logger::logMessage(LogLevel::kError, __VA_ARGS__)
