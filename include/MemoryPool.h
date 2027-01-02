#pragma once
#include <vector>
#include <memory>    // shared_ptr
#include <mutex>
#include <atomic>


template <typename T>
class MemoryPool {
public:
    MemoryPool(size_t initial_size = 100, size_t max_pool_size = 1000)
        : max_size_(max_pool_size), allocated_(0) {
        // pool holds T* and creates shared_ptr only on checkout
        for (size_t i = 0; i < initial_size; ++i) {
            pool_.push_back(new T());
        }
    }

    ~MemoryPool() {
        for (T* ptr : pool_) {
            delete ptr;
        }
    }

    std::shared_ptr<T> acquireObject() {
        T* raw = nullptr;
        {
            // pool_ is shared with returnToPool
            std::lock_guard<std::mutex> lock(mutex_);
            if (!pool_.empty()) {
                raw = pool_.back();
                pool_.pop_back();
            }
        }

        if (raw == nullptr) {
            raw = new T();
            if (allocated_.fetch_add(1, std::memory_order_relaxed) >= max_size_) {
                allocated_.fetch_sub(1, std::memory_order_relaxed);
                return std::shared_ptr<T>(raw);
            }
        } else {
            allocated_.fetch_add(1, std::memory_order_relaxed);
        }

        return std::shared_ptr<T>(raw, [this](T* ptr) { returnToPool(ptr); });
    }

    size_t poolSize() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return pool_.size();
    }

private:
    void returnToPool(T* ptr) {
        ptr->reset();

        std::lock_guard<std::mutex> lock(mutex_);
        if (pool_.size() < max_size_) {
            pool_.push_back(ptr);
        } else {
            delete ptr;
        }
    
        allocated_.fetch_sub(1, std::memory_order_relaxed);
    }

    std::vector<T*> pool_;            
    mutable std::mutex mutex_;
    const size_t max_size_;           
    std::atomic<size_t> allocated_;   // object count out of pool
};
