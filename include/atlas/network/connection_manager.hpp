#pragma once

#include "atlas/common/metrics.hpp"

#include <cstddef>
#include <mutex>
#include <unordered_set>

namespace atlas {

// Tracks active client socket descriptors, enforces connection limits,
// and coordinates graceful shutdown of in-flight client sockets.
class ConnectionManager {
public:
    ConnectionManager(size_t max_connections, MetricsCollector* metrics = nullptr);

    // Attempts to register fd; returns false if max_connections is reached or closed.
    bool register_connection(int fd);
    void unregister_connection(int fd);
    void shutdown_all();

    size_t active_count() const;

private:
    size_t max_connections_;
    MetricsCollector* metrics_;
    mutable std::mutex mu_;
    bool closed_ = false;
    std::unordered_set<int> active_fds_;
};

}  // namespace atlas
