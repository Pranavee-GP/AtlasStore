#pragma once

#include "atlas/common/config.hpp"
#include "atlas/ds/consistent_hash.hpp"

#include <atomic>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <optional>
#include <shared_mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace atlas {

struct NodeHealth {
    NodeEndpoint endpoint;
    bool healthy = true;
    uint32_t consecutive_failures = 0;
    uint64_t last_rtt_us = 0;
};

// Manages cluster membership, consistent hashing ring, and periodic node health checks.
class NodeManager {
public:
    explicit NodeManager(const ClusterConfig& config);
    ~NodeManager();

    NodeManager(const NodeManager&) = delete;
    NodeManager& operator=(const NodeManager&) = delete;

    void set_recovery_callback(std::function<void(const std::string&)> cb);

    void start_health_checks();
    void stop_health_checks();

    // Runs one immediate health probe across all nodes (useful for tests and CLI).
    void check_all_nodes_now();

    std::vector<NodeEndpoint> preference_list(const std::string& key, size_t rf) const;
    std::optional<NodeEndpoint> get_endpoint(const std::string& node_id) const;
    std::vector<NodeHealth> all_node_health() const;
    std::vector<NodeEndpoint> healthy_endpoints() const;

    bool is_healthy(const std::string& node_id) const;
    void mark_unhealthy(const std::string& node_id);
    void mark_healthy(const std::string& node_id, uint64_t rtt_us = 0);

    size_t replication_factor() const noexcept { return replication_factor_; }

private:
    void health_loop();

    int rpc_timeout_ms_;
    int health_interval_ms_;
    size_t replication_factor_;

    mutable std::shared_mutex mu_;
    ConsistentHashRing ring_;
    std::unordered_map<std::string, NodeHealth> nodes_;
    std::function<void(const std::string&)> on_recovered_;

    std::atomic<bool> running_{false};
    std::mutex cv_mu_;
    std::condition_variable cv_;
    std::thread health_thread_;
};

}  // namespace atlas
