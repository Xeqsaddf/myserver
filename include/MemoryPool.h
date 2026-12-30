#pragma once
#include <vector>
#include <memory>    // 共享指针
#include <mutex>
#include <atomic>

// 模板对象池，池中存放裸指针，借出时包装成 shared_ptr
// 删除器在引用计数归零时把裸指针还回池里
// T 必须提供 reset()，用于清理上一个使用者留下的状态
template <typename T>
class MemoryPool {
public:
    // initial_size 是预建对象数量
    // max_pool_size 限制池中对象数量，也限制新建对象的数量
    MemoryPool(size_t initial_size = 100, size_t max_pool_size = 1000)
        : max_size_(max_pool_size), allocated_(0) {
        // 池持有裸对象，借出时才创建 shared_ptr，空闲对象不携带控制块
        for (size_t i = 0; i < initial_size; ++i) {
            pool_.push_back(new T());
        }
    }

    // 删除池中剩余的对象
    // 池必须比借出的 shared_ptr 活得久，删除器捕获了池的 this
    ~MemoryPool() {
        for (T* ptr : pool_) {
            delete ptr;
        }
    }

    // 借出一个对象，池中有空闲对象就复用，否则新建
    // 每个借出的对象都会增加 allocated_
    std::shared_ptr<T> acquireObject() {
        T* raw = nullptr;

        {
            // 在锁内读取 pool_，锁外读会和并发的 push_back/pop_back 构成数据竞争
            std::lock_guard<std::mutex> lock(mutex_);
            if (!pool_.empty()) {
                raw = pool_.back();
                pool_.pop_back();
            }
        }

        if (raw == nullptr) {
            raw = new T();
            // fetch_add 返回自增前的值，所以比较用的是旧值
            // 计数只需要原子性，relaxed 序足够
            if (allocated_.fetch_add(1, std::memory_order_relaxed) >= max_size_) {
                allocated_.fetch_sub(1, std::memory_order_relaxed);
                // 超过上限：返回不带池删除器的普通 shared_ptr
                // 引用计数归零时真正 delete，不再回池
                return std::shared_ptr<T>(raw);
            }
        } else {
            // 对象离开池，计入借出数量
            allocated_.fetch_add(1, std::memory_order_relaxed);
        }

        // 包装裸指针，引用计数归零时删除器把它还回池里
        return std::shared_ptr<T>(raw, [this](T* ptr) { returnToPool(ptr); });
    }

    // 返回池中当前对象数量
    size_t poolSize() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return pool_.size();
    }

private:
    // 删除器调用，把裸指针还回池里
    void returnToPool(T* ptr) {
        // 重置对象状态，避免下一个使用者看到残留数据
        ptr->reset();

        std::lock_guard<std::mutex> lock(mutex_);
        if (pool_.size() < max_size_) {
            pool_.push_back(ptr);
        } else {
            // 池满，直接删除对象
            delete ptr;
        }
        // 无论回池还是删除，对象都不再借出
        allocated_.fetch_sub(1, std::memory_order_relaxed);
    }

    std::vector<T*> pool_;            // 裸指针，不携带控制块
    // mutable 允许 const 成员加锁：poolSize() 是 const，但加锁会修改 mutex
    mutable std::mutex mutex_;
    const size_t max_size_;           // 池容量，同时限制新建数量
    std::atomic<size_t> allocated_;   // 当前借出的对象数
};
