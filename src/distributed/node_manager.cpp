#include "atlas/distributed/node_manager.hpp"
#include "atlas/network/tcp_client.hpp"

#include <chrono>

namespace atlas {

NodeManager::NodeManager(const ClusterConfig& config)
    : rpc_timeout_ms_(config.rpc_timeout_ms),
      health_interval_ms_(config.health_check_interval_ms),
      replication_factor_(config.replication_factor),
      ring_(config.virtual_nodes_per_node) {
    for (const auto& ep : config.nodes) {
        ring_.add_node(ep.node_id);
        nodes_[ep.node_id] = NodeHealth{ep, true, 0, 0};
    }
}

NodeManager::~NodeManager() {
    stop_health_checks();
}

void NodeManager::set_recovery_callback(std::function<void(const std::string&)> cb) {
    std::unique_lock<std::shared_mutex> lock(mu_);
    on_recovered_ = std::move(cb);
}

void NodeManager::start_health_checks() {
    bool expected = false;
    if (!running_.compare_exchange_strong(expected, true, std::memory_order_acq_rel)) {
        return;
    }
    health_thread_ = std::thread([this]() { health_loop(); });
}

void NodeManager::stop_health_checks() {
    bool expected = true;
    if (!running_.compare_exchange_strong(expected, false, std::memory_order_acq_rel)) {
        return;
    }
    cv_.notify_all();
    if (health_thread_.joinable()) {
        health_thread_.join();
    }
}

void NodeManager::health_loop() {
    while (running_.load(std::memory_order_acquire)) {
        std::unique_lock<std::mutex> lk(cv_mu_);
        cv_.wait_for(lk, std::chrono::milliseconds(health_interval_ms_), [this]() {
            return !running_.load(std::memory_order_acquire);
        });
        if (!running_.load(std::memory_order_acquire)) {
            break;
        }
        lk.unlock();
        check_all_nodes_now();
    }
}

void NodeManager::check_all_nodes_now() {
    std::vector<NodeEndpoint> endpoints;
    {
        std::shared_lock<std::shared_mutex> lock(mu_);
        endpoints.reserve(nodes_.size());
        for (const auto& [id, nh] : nodes_) {
            endpoints.push_back(nh.endpoint);
        }
    }

    Request health_req{"HEALTH", {}};
    for (const auto& ep : endpoints) {
        auto start = std::chrono::steady_clock::now();
        auto res = TcpClient::call(ep.host, ep.port, health_req, rpc_timeout_ms_);
        auto rtt_us = static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::microseconds>(
                std::chrono::steady_clock::now() - start)
                .count());
        if (res.ok() && res.value().status == StatusCode::OK) {
            mark_healthy(ep.node_id, rtt_us);
        } else {
            mark_unhealthy(ep.node_id);
        }
    }
}

std::vector<NodeEndpoint> NodeManager::preference_list(const std::string& key, size_t rf) const {
    std::shared_lock<std::shared_mutex> lock(mu_);
    auto ids = ring_.get_preference_list(key, rf);
    std::vector<NodeEndpoint> out;
    out.reserve(ids.size());
    for (const auto& id : ids) {
        auto it = nodes_.find(id);
        if (it != nodes_.end()) {
            out.push_back(it->second.endpoint);
        }
    }
    return out;
}

std::optional<NodeEndpoint> NodeManager::get_endpoint(const std::string& node_id) const {
    std::shared_lock<std::shared_mutex> lock(mu_);
    auto it = nodes_.find(node_id);
    if (it == nodes_.end()) {
        return std::nullopt;
    }
    return it->second.endpoint;
}

std::vector<NodeHealth> NodeManager::all_node_health() const {
    std::shared_lock<std::shared_mutex> lock(mu_);
    std::vector<NodeHealth> out;
    out.reserve(nodes_.size());
    for (const auto& [id, nh] : nodes_) {
        out.push_back(nh);
    }
    return out;
}

std::vector<NodeEndpoint> NodeManager::healthy_endpoints() const {
    std::shared_lock<std::shared_mutex> lock(mu_);
    std::vector<NodeEndpoint> out;
    for (const auto& [id, nh] : nodes_) {
        if (nh.healthy) {
            out.push_back(nh.endpoint);
        }
    }
    return out;
}

bool NodeManager::is_healthy(const std::string& node_id) const {
    std::shared_lock<std::shared_mutex> lock(mu_);
    auto it = nodes_.find(node_id);
    return it != nodes_.end() && it->second.healthy;
}

void NodeManager::mark_unhealthy(const std::string& node_id) {
    std::unique_lock<std::shared_mutex> lock(mu_);
    auto it = nodes_.find(node_id);
    if (it != nodes_.end()) {
        it->second.healthy = false;
        ++it->second.consecutive_failures;
    }
}

void NodeManager::mark_healthy(const std::string& node_id, uint64_t rtt_us) {
    std::function<void(const std::string&)> cb_copy;
    bool transitioned_up = false;
    {
        std::unique_lock<std::shared_mutex> lock(mu_);
        auto it = nodes_.find(node_id);
        if (it == nodes_.end()) {
            return;
        }
        if (!it->second.healthy) {
            transitioned_up = true;
            cb_copy = on_recovered_;
        }
        it->second.healthy = true;
        it->second.consecutive_failures = 0;
        it->second.last_rtt_us = rtt_us;
    }
    if (transitioned_up && cb_copy) {
        cb_copy(node_id);
    }
}

}  // namespace atlas
