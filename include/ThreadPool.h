#pragma once
#include <vector>
#include <queue>
#include <thread>
#include <mutex>
#include <condition_variable>
#include <functional>
#include <future>
#include <memory>
#include <stdexcept>
#include <type_traits>
#include <utility>


class ThreadPool {
public:
    ThreadPool(size_t thread_count, size_t max_queue_size)
        : stop_(false), max_queue_size_(max_queue_size) {
        if (thread_count == 0) {
            throw std::invalid_argument("ThreadPool requires at least one thread");
        }
        if (max_queue_size == 0) {
            throw std::invalid_argument("ThreadPool queue size must be positive");
        }

        for (size_t i = 0; i < thread_count; ++i) {
            workers_.emplace_back([this] {
                while(true) {
                    std::function<void()> task;
                    {
                        std::unique_lock<std::mutex> lock(this->queue_mutex_);

                        this->condition_.wait(lock, [this] {
                            return this->stop_ || !this->tasks_.empty();
                        });
                        if (this->stop_ && this->tasks_.empty()) return;

                        task = std::move(this->tasks_.front());
                        this->tasks_.pop();
                    }
                    task();
                }
            });
        }
    }

    ~ThreadPool() {
        {
            std::unique_lock<std::mutex> lock(queue_mutex_);
            stop_ = true;
        }
        condition_.notify_all();
        for(std::thread& worker: workers_) {
            worker.join();
        }
    }

    template<class F, class... Args>
    auto enqueue(F&& f, Args&&... args)
        -> std::future<std::invoke_result_t<F, Args...>> {
        
        using return_type = std::invoke_result_t<F, Args...>;
        auto task = std::make_shared<std::packaged_task<return_type()>>(
            std::bind(std::forward<F>(f), std::forward<Args>(args)...)
        );
        std::future<return_type> res = task->get_future();

        {
            std::unique_lock<std::mutex> lock(queue_mutex_);
            if (tasks_.size() >= max_queue_size_) {
                throw std::runtime_error("ThreadPool queue is full");
            }

            // lambda adapts packaged_task to std::function<void()>
            tasks_.emplace([task = std::move(task)]() { (*task)(); });
        }

        condition_.notify_one();
        return res;
    }

private:
    std::vector<std::thread> workers_;
    std::queue<std::function<void()>> tasks_;
    std::mutex queue_mutex_;
    std::condition_variable condition_;
    bool stop_;
    size_t max_queue_size_;
};
