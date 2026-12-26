#include "atlas/network/connection_manager.hpp"

#include <sys/socket.h>

namespace atlas {

ConnectionManager::ConnectionManager(size_t max_connections, MetricsCollector* metrics)
    : max_connections_(max_connections == 0 ? 1 : max_connections), metrics_(metrics) {}

bool ConnectionManager::register_connection(int fd) {
    std::lock_guard<std::mutex> lock(mu_);
    if (closed_ || active_fds_.size() >= max_connections_) {
        return false;
    }
    active_fds_.insert(fd);
    if (metrics_) {
        metrics_->inc_active_connections();
    }
    return true;
}

void ConnectionManager::unregister_connection(int fd) {
    std::lock_guard<std::mutex> lock(mu_);
    if (active_fds_.erase(fd) > 0 && metrics_) {
        metrics_->dec_active_connections();
    }
}

void ConnectionManager::shutdown_all() {
    std::lock_guard<std::mutex> lock(mu_);
    closed_ = true;
    for (int fd : active_fds_) {
        ::shutdown(fd, SHUT_RDWR);
    }
}

size_t ConnectionManager::active_count() const {
    std::lock_guard<std::mutex> lock(mu_);
    return active_fds_.size();
}

}  // namespace atlas
