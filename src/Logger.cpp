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
    // one log entry in the queue
    struct Entry {
        LogLevel level;
        std::chrono::system_clock::time_point time;
        std::string message;
    };

    const char* levelName(LogLevel level) {
        switch (level) {
            case LogLevel::kInfo: return "INFO";
            case LogLevel::kWarning: return "WARNING";
            case LogLevel::kError: return "ERROR";
        }
        return "INFO";
    }

    // logger singleton: callers enqueue, a background thread writes the file
    class LoggerImpl {
    public:
        static LoggerImpl& instance() {
            static LoggerImpl impl;
            return impl;
        }

        // producers call log() to push entries into the queue
        void log(LogLevel level, const char* format, va_list args) {
            // measure formatted length first, then allocate the string to avoid truncation
            va_list copy;
            va_copy(copy, args);
            const int needed = std::vsnprintf(nullptr, 0, format, copy);
            va_end(copy);

            std::string message;
            if (needed > 0) {
                // vsnprintf writes at most size-1 bytes and appends '\0'
                message.resize(static_cast<std::size_t>(needed) + 1);
                std::vsnprintf(message.data(), message.size(), format, args);
                message.resize(static_cast<std::size_t>(needed));
            }

            // only enqueue in the critical section; file IO runs on the background thread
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
        // create a worker to get logs from queue
        LoggerImpl() { 
            worker_ = std::thread(&LoggerImpl::run, this);
        }

        void run() {
            // keep the file open for the whole process
            std::ofstream file("server.log", std::ios::app);
            if (!file.is_open()) {
                std::fprintf(stderr, "cannot open server.log\n");
            }

            while (true) {
                // pop one entry from the queue
                Entry entry;
                {
                    std::unique_lock<std::mutex> lock(mutex_);
                    cv_.wait(lock, [this] { return stop_ || !queue_.empty(); });

                    // drain remaining entries before exiting
                    if (stop_ && queue_.empty()) break;

                    entry = std::move(queue_.front());
                    queue_.pop_front();
                }

                // time formatting runs only on the background thread, so localtime_r is not called concurrently
                const std::time_t time = std::chrono::system_clock::to_time_t(entry.time);
                std::tm tm {};
                localtime_r(&time, &tm);

                // format the timestamp
                char stamp[32];
                std::strftime(stamp, sizeof(stamp), "%Y-%m-%d %H:%M:%S", &tm);

                file << stamp << " [" << levelName(entry.level) << "] "
                     << entry.message << '\n';

                // flush the buffer to the kernel
                file.flush();
            }
        } 
        std::mutex mutex_;
        std::condition_variable cv_;
        std::deque<Entry> queue_;
        bool stop_ = false;
        std::thread worker_; // background thread write log from queue_
    };
}  // namespace

void Logger::logMessage(LogLevel level, const char* format, ...) {
    va_list args;
    va_start(args, format);
    LoggerImpl::instance().log(level, format, args);
    va_end(args);
}
