#include "atlas/distributed/cluster_router.hpp"

#include <limits>
#include <sstream>

namespace atlas {

namespace {

size_t parse_limit(const std::string& s, size_t fallback) {
    try {
        return static_cast<size_t>(std::stoull(s));
    } catch (...) {
        return fallback;
    }
}

}  // namespace

ClusterRouter::ClusterRouter(ClusterConfig config) : config_(std::move(config)) {
    metrics_ = std::make_unique<MetricsCollector>();
    node_mgr_ = std::make_unique<NodeManager>(config_);
    recovery_mgr_ = std::make_unique<RecoveryManager>(
        *node_mgr_, config_.rpc_timeout_ms, metrics_.get());
    repl_mgr_ = std::make_unique<ReplicationManager>(
        config_, *node_mgr_, *recovery_mgr_, metrics_.get());

    node_mgr_->set_recovery_callback([this](const std::string& recovered_node_id) {
        (void)recovery_mgr_->recover_node(recovered_node_id);
    });
}

ClusterRouter::~ClusterRouter() {
    stop();
}

Status ClusterRouter::start() {
    Status valid = config_.validate();
    if (!valid.ok()) {
        return valid;
    }
    node_mgr_->check_all_nodes_now();
    node_mgr_->start_health_checks();
    return Status::Ok();
}

void ClusterRouter::stop() {
    if (node_mgr_) {
        node_mgr_->stop_health_checks();
    }
}

Status ClusterRouter::put(const Key& key, const Value& value) {
    return repl_mgr_->replicated_put(key, value);
}

Result<Value> ClusterRouter::get(const Key& key) {
    return repl_mgr_->replicated_get(key);
}

Status ClusterRouter::update(const Key& key, const Value& value) {
    return repl_mgr_->replicated_update(key, value);
}

Status ClusterRouter::del(const Key& key) {
    return repl_mgr_->replicated_delete(key);
}

Result<bool> ClusterRouter::exists(const Key& key) {
    return repl_mgr_->replicated_exists(key);
}

Result<std::vector<KeyValue>> ClusterRouter::scan_prefix(
    const std::string& prefix, size_t limit) {
    return repl_mgr_->distributed_scan_prefix(prefix, limit);
}

Result<std::vector<KeyValue>> ClusterRouter::range_query(
    const Key& start_key, const Key& end_key, size_t limit) {
    return repl_mgr_->distributed_range_query(start_key, end_key, limit);
}

Result<std::vector<KeyValue>> ClusterRouter::query_index(
    const std::string& field, const std::string& value, size_t limit) {
    return repl_mgr_->distributed_query_index(field, value, limit);
}

Response ClusterRouter::handle(const Request& req) {
    const std::string& op = req.op;
    if (op == "PUT") {
        return Response::FromStatus(put(req.args[0], req.args[1]));
    }
    if (op == "GET") {
        auto res = get(req.args[0]);
        if (!res.ok()) {
            return Response::FromStatus(res.status());
        }
        return Response::Ok({res.take_value()});
    }
    if (op == "UPDATE") {
        return Response::FromStatus(update(req.args[0], req.args[1]));
    }
    if (op == "DELETE") {
        return Response::FromStatus(del(req.args[0]));
    }
    if (op == "EXISTS") {
        auto res = exists(req.args[0]);
        if (!res.ok()) {
            return Response::FromStatus(res.status());
        }
        return Response::Ok({res.value() ? "1" : "0"});
    }
    if (op == "SCAN") {
        size_t limit = req.args.size() >= 2
                           ? parse_limit(req.args[1], std::numeric_limits<size_t>::max())
                           : std::numeric_limits<size_t>::max();
        auto res = scan_prefix(req.args[0], limit);
        if (!res.ok()) {
            return Response::FromStatus(res.status());
        }
        std::vector<std::string> items;
        items.reserve(res.value().size() * 3);
        for (const auto& kv : res.value()) {
            items.push_back(kv.key);
            items.push_back(kv.value);
            items.push_back(std::to_string(kv.timestamp));
        }
        return Response::Ok(std::move(items));
    }
    if (op == "QUERY_RANGE") {
        size_t limit = req.args.size() >= 3
                           ? parse_limit(req.args[2], std::numeric_limits<size_t>::max())
                           : std::numeric_limits<size_t>::max();
        auto res = range_query(req.args[0], req.args[1], limit);
        if (!res.ok()) {
            return Response::FromStatus(res.status());
        }
        std::vector<std::string> items;
        items.reserve(res.value().size() * 3);
        for (const auto& kv : res.value()) {
            items.push_back(kv.key);
            items.push_back(kv.value);
            items.push_back(std::to_string(kv.timestamp));
        }
        return Response::Ok(std::move(items));
    }
    if (op == "QUERY_INDEX") {
        size_t limit = req.args.size() >= 3
                           ? parse_limit(req.args[2], std::numeric_limits<size_t>::max())
                           : std::numeric_limits<size_t>::max();
        auto res = query_index(req.args[0], req.args[1], limit);
        if (!res.ok()) {
            return Response::FromStatus(res.status());
        }
        std::vector<std::string> items;
        items.reserve(res.value().size() * 3);
        for (const auto& kv : res.value()) {
            items.push_back(kv.key);
            items.push_back(kv.value);
            items.push_back(std::to_string(kv.timestamp));
        }
        return Response::Ok(std::move(items));
    }
    if (op == "HEALTH") {
        std::vector<std::string> items;
        for (const auto& nh : cluster_health()) {
            items.push_back(nh.endpoint.node_id + "=" + (nh.healthy ? "UP" : "DOWN"));
        }
        return Response::Ok(std::move(items));
    }
    if (op == "STATS") {
        std::ostringstream oss;
        oss << "cluster_router N=" << config_.replication_factor
            << " W=" << config_.write_quorum
            << " R=" << config_.read_quorum
            << " " << metrics_->snapshot().format();
        return Response::Ok({oss.str()});
    }
    return Response::FromStatus(Status::InvalidArgument("unsupported cluster op: " + op));
}

void ClusterRouter::check_health_now() {
    node_mgr_->check_all_nodes_now();
}

Result<RecoveryReport> ClusterRouter::recover_node(const std::string& node_id) {
    return recovery_mgr_->recover_node(node_id);
}

std::vector<NodeHealth> ClusterRouter::cluster_health() const {
    return node_mgr_->all_node_health();
}

size_t ClusterRouter::pending_hints(const std::string& node_id) const {
    return recovery_mgr_->pending_hints(node_id);
}

MetricsSnapshot ClusterRouter::metrics() const {
    return metrics_->snapshot();
}

}  // namespace atlas
