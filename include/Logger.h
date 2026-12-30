#pragma once

// 日志级别，只决定写入文本里的标签，不做过滤
enum class LogLevel {
    kInfo,
    kWarning,
    kError
};

// 异步日志写入，调用方只负责格式化并入队，独立线程负责写文件
class Logger {
public:
    // 写入一条日志
    // format 是 printf 风格的格式串，后面跟可变参数
    static void logMessage(LogLevel level, const char* format, ...);
};

#define LOG_INFO(...) Logger::logMessage(LogLevel::kInfo, __VA_ARGS__)
#define LOG_WARNING(...) Logger::logMessage(LogLevel::kWarning, __VA_ARGS__)
#define LOG_ERROR(...) Logger::logMessage(LogLevel::kError, __VA_ARGS__)
