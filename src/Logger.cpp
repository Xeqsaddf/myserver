#include "Logger.h"

#include <chrono>
#include <condition_variable>
#include <cstdarg>
#include <cstdio>
#include <ctime>
#include <deque>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>
#include <utility>

namespace {
    // 队列里的一个日志条目
    struct Entry {
        LogLevel level;
        std::chrono::system_clock::time_point time;
        std::string message;
    };

    // 把级别转成日志文本里的标签
    const char* levelName(LogLevel level) {
        switch (level) {
            case LogLevel::kInfo: return "INFO";
            case LogLevel::kWarning: return "WARNING";
            case LogLevel::kError: return "ERROR";
        }
        return "INFO";
    }

    // 日志单例：调用线程入队，后台线程写文件
    class LoggerImpl {
    public:
        static LoggerImpl& instance() {
            static LoggerImpl impl; // 静态局部变量，只初始化一次
            return impl;
        }

        // 生产者调用 log() 往缓冲区队列写入日志
        void log(LogLevel level, const char* format, va_list args) {
            // 计算格式化后的长度，再分配字符串，避免固定缓冲区截断
            va_list copy;
            va_copy(copy, args);
            const int needed = std::vsnprintf(nullptr, 0, format, copy);
            va_end(copy);

            std::string message;
            if (needed > 0) {
                // vsnprint 会写入 size-1 个字节 结尾补 \0   
                message.resize(static_cast<std::size_t>(needed) + 1);
                std::vsnprintf(message.data(), message.size(), format, args);
                message.resize(static_cast<std::size_t>(needed));
            }

            // 临界区只有入队，文件 IO 在后台线程
            {
                std::lock_guard<std::mutex> lock(mutex_);
                queue_.push_back(Entry{
                    level,
                    std::chrono::system_clock::now(),
                    std::move(message)
                });
            }
            cv_.notify_one();
        }

        ~LoggerImpl() {
            {
                std::lock_guard<std::mutex> lock(mutex_);
                stop_ = true;
            }
            cv_.notify_all();
            if (worker_.joinable()) worker_.join();
        }

    private:
        // 创建一个工作线程用于从缓冲区读取日志
        LoggerImpl() { 
            worker_ = std::thread(&LoggerImpl::run, this);
        }

        void run() {
            // 文件常开，进程内只打开一次
            std::ofstream file("server.log", std::ios::app);
            if (!file.is_open()) {
                std::fprintf(stderr, "cannot open server.log\n");
            }

            while (true) {
                // 从缓冲区取出一条日志
                Entry entry;
                {
                    std::unique_lock<std::mutex> lock(mutex_);
                    cv_.wait(lock, [this] { return stop_ || !queue_.empty(); });

                    // 停止时先把队列里的日志写完
                    if (stop_ && queue_.empty()) break;

                    entry = std::move(queue_.front());
                    queue_.pop_front();
                }

                // 时间格式化只在后台线程执行，std::localtime 不会并发调用
                const std::time_t time = std::chrono::system_clock::to_time_t(entry.time);
                std::tm tm {};
                localtime_r(&time, &tm);

                // 转换成时间戳的形式
                char stamp[32];
                std::strftime(stamp, sizeof(stamp), "%Y-%m-%d %H:%M:%S", &tm);

                file << stamp << " [" << levelName(entry.level) << "] "
                     << entry.message << '\n';

                // 清空缓冲区，强制提交给内核
                file.flush();
            }
        } 
        std::mutex mutex_;
        std::condition_variable cv_;
        std::deque<Entry> queue_;
        bool stop_ = false;
        std::thread worker_;
    };
}  // namespace

void Logger::logMessage(LogLevel level, const char* format, ...) {
    va_list args;
    va_start(args, format);
    LoggerImpl::instance().log(level, format, args);
    va_end(args);
}
