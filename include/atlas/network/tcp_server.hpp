#pragma once

#include "atlas/common/config.hpp"
#include "atlas/common/metrics.hpp"
#include "atlas/common/status.hpp"
#include "atlas/concurrency/thread_pool.hpp"
#include "atlas/network/connection_manager.hpp"
#include "atlas/network/request_router.hpp"

#include <atomic>
#include <memory>
#include <thread>

namespace atlas {

// Multi-threaded POSIX TCP server backed by ConnectionManager and a bounded ThreadPool.
class TcpServer {
public:
    TcpServer(
        ServerConfig config,
        std::shared_ptr<RequestRouter> router,
        MetricsCollector* metrics = nullptr);
    ~TcpServer();

    TcpServer(const TcpServer&) = delete;
    TcpServer& operator=(const TcpServer&) = delete;

    Status start();
    void stop();

    bool is_running() const noexcept { return running_.load(std::memory_order_acquire); }
    uint16_t bound_port() const noexcept { return bound_port_; }

private:
    void accept_loop();
    void handle_client(int client_fd);

    ServerConfig config_;
    std::shared_ptr<RequestRouter> router_;
    MetricsCollector* metrics_;

    int listen_fd_ = -1;
    uint16_t bound_port_ = 0;
    std::atomic<bool> running_{false};
    std::unique_ptr<ConnectionManager> conn_mgr_;
    std::unique_ptr<ThreadPool> pool_;
    std::thread accept_thread_;
};

}  // namespace atlas
