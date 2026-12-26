#include "atlas/concurrency/thread_pool.hpp"

#include <algorithm>

namespace atlas {

ThreadPool::ThreadPool(size_t worker_count, size_t max_queue_size)
    : max_queue_size_(std::max<size_t>(1, max_queue_size)) {
    const size_t n = std::max<size_t>(1, worker_count);
    workers_.reserve(n);
    for (size_t i = 0; i < n; ++i) {
        workers_.emplace_back([this]() { worker_loop(); });
    }
}

ThreadPool::~ThreadPool() {
    shutdown(true);
}

bool ThreadPool::try_submit(std::function<void()> task) {
    if (!task) {
        return false;
    }
    {
        std::lock_guard<std::mutex> lock(mu_);
        if (stopping_.load(std::memory_order_acquire) || queue_.size() >= max_queue_size_) {
            return false;
        }
        queue_.push(std::move(task));
    }
    not_empty_.notify_one();
    return true;
}

bool ThreadPool::submit(std::function<void()> task) {
    if (!task) {
        return false;
    }
    {
        std::unique_lock<std::mutex> lock(mu_);
        not_full_.wait(lock, [this]() {
            return stopping_.load(std::memory_order_acquire) || queue_.size() < max_queue_size_;
        });
        if (stopping_.load(std::memory_order_acquire)) {
            return false;
        }
        queue_.push(std::move(task));
    }
    not_empty_.notify_one();
    return true;
}

void ThreadPool::shutdown(bool drain) {
    {
        std::lock_guard<std::mutex> lock(mu_);
        if (joined_) {
            return;
        }
        stopping_.store(true, std::memory_order_release);
        drain_on_stop_ = drain;
        if (!drain) {
            std::queue<std::function<void()>> empty;
            std::swap(queue_, empty);
        }
    }
    not_empty_.notify_all();
    not_full_.notify_all();

    for (auto& w : workers_) {
        if (w.joinable()) {
            w.join();
        }
    }

    std::lock_guard<std::mutex> lock(mu_);
    joined_ = true;
}

size_t ThreadPool::pending_tasks() const {
    std::lock_guard<std::mutex> lock(mu_);
    return queue_.size();
}

void ThreadPool::worker_loop() {
    while (true) {
        std::function<void()> task;
        {
            std::unique_lock<std::mutex> lock(mu_);
            not_empty_.wait(lock, [this]() {
                return !queue_.empty() || stopping_.load(std::memory_order_acquire);
            });
            if (queue_.empty()) {
                if (stopping_.load(std::memory_order_acquire)) {
                    return;
                }
                continue;
            }
            if (stopping_.load(std::memory_order_acquire) && !drain_on_stop_) {
                return;
            }
            task = std::move(queue_.front());
            queue_.pop();
        }
        not_full_.notify_one();

        active_tasks_.fetch_add(1, std::memory_order_relaxed);
        try {
            task();
        } catch (...) {
            // Isolate worker threads from uncaught task exceptions.
        }
        active_tasks_.fetch_sub(1, std::memory_order_relaxed);
    }
}

}  // namespace atlas
