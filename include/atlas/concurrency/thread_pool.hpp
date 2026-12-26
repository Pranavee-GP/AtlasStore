#pragma once

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <queue>
#include <stdexcept>
#include <thread>
#include <type_traits>
#include <vector>

namespace atlas {

// Fixed-size worker thread pool with a bounded FIFO task queue for backpressure
// and deterministic graceful shutdown.
class ThreadPool {
public:
    ThreadPool(size_t worker_count, size_t max_queue_size);
    ~ThreadPool();

    ThreadPool(const ThreadPool&) = delete;
    ThreadPool& operator=(const ThreadPool&) = delete;

    // Non-blocking submit: returns false immediately if queue is full or pool is stopping.
    bool try_submit(std::function<void()> task);

    // Blocking submit: waits until queue space is available, returns false if stopping.
    bool submit(std::function<void()> task);

    // Submits a callable returning R and returns a future for its result.
    template <typename Fn>
    auto submit_future(Fn&& fn) -> std::future<std::invoke_result_t<Fn>> {
        using R = std::invoke_result_t<Fn>;
        auto pkg = std::make_shared<std::packaged_task<R()>>(std::forward<Fn>(fn));
        std::future<R> fut = pkg->get_future();
        bool ok = submit([pkg]() { (*pkg)(); });
        if (!ok) {
            throw std::runtime_error("ThreadPool is shutting down");
        }
        return fut;
    }

    // Stops accepting new tasks. If drain == true, workers finish all queued tasks first.
    void shutdown(bool drain = true);

    size_t worker_count() const noexcept { return workers_.size(); }
    size_t max_queue_size() const noexcept { return max_queue_size_; }
    size_t pending_tasks() const;
    size_t active_tasks() const noexcept { return active_tasks_.load(std::memory_order_relaxed); }
    bool is_stopping() const noexcept { return stopping_.load(std::memory_order_acquire); }

private:
    void worker_loop();

    size_t max_queue_size_;
    mutable std::mutex mu_;
    std::condition_variable not_empty_;
    std::condition_variable not_full_;
    std::queue<std::function<void()>> queue_;
    std::vector<std::thread> workers_;

    std::atomic<bool> stopping_{false};
    bool drain_on_stop_ = true;
    bool joined_ = false;
    std::atomic<size_t> active_tasks_{0};
};

}  // namespace atlas
