#include "atlas/distributed/replication_manager.hpp"
#include "atlas/network/tcp_client.hpp"

#include <algorithm>
#include <chrono>
#include <thread>
#include <unordered_map>

namespace atlas {

ReplicationManager::ReplicationManager(
    ClusterConfig config,
    NodeManager& node_mgr,
    RecoveryManager& recovery_mgr,
    MetricsCollector* metrics)
    : config_(std::move(config)),
      node_mgr_(node_mgr),
      recovery_mgr_(recovery_mgr),
      metrics_(metrics) {}

Result<Response> ReplicationManager::call_with_retry(
    const NodeEndpoint& ep, const Request& req) {
    Status last_err = Status::Unavailable("RPC failed");
    const int attempts = std::max(1, config_.max_retries + 1);

    for (int attempt = 0; attempt < attempts; ++attempt) {
        auto start = std::chrono::steady_clock::now();
        auto res = TcpClient::call(ep.host, ep.port, req, config_.rpc_timeout_ms);
        if (res.ok()) {
            auto rtt_us = static_cast<uint64_t>(
                std::chrono::duration_cast<std::chrono::microseconds>(
                    std::chrono::steady_clock::now() - start)
                    .count());
            node_mgr_.mark_healthy(ep.node_id, rtt_us);
            return res;
        }
        last_err = res.status();
        if (attempt + 1 < attempts) {
            if (metrics_) {
                metrics_->inc_replication_retries();
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(15 * (attempt + 1)));
        }
    }

    node_mgr_.mark_unhealthy(ep.node_id);
    return last_err;
}

Status ReplicationManager::replicated_put(const Key& key, const Value& value) {
    if (key.empty()) {
        return Status::InvalidArgument("key must not be empty");
    }
    Timestamp ts = now_micros();
    auto replicas = node_mgr_.preference_list(key, config_.replication_factor);
    if (replicas.size() < config_.write_quorum) {
        return Status::QuorumFailed("insufficient replicas configured for write quorum");
    }

    Request req{"REPL_PUT", {key, value, std::to_string(ts)}};
    size_t acks = 0;
    for (const auto& ep : replicas) {
        auto res = call_with_retry(ep, req);
        if (res.ok() && res.value().status == StatusCode::OK) {
            ++acks;
        } else {
            recovery_mgr_.record_hint(ep.node_id, Hint{false, key, value, ts});
        }
    }

    if (metrics_) {
        metrics_->inc_puts();
    }
    if (acks >= config_.write_quorum) {
        return Status::Ok();
    }
    return Status::QuorumFailed(
        "write quorum failed: acks=" + std::to_string(acks) +
        " required=" + std::to_string(config_.write_quorum));
}

Status ReplicationManager::replicated_delete(const Key& key) {
    if (key.empty()) {
        return Status::InvalidArgument("key must not be empty");
    }
    Timestamp ts = now_micros();
    auto replicas = node_mgr_.preference_list(key, config_.replication_factor);
    if (replicas.size() < config_.write_quorum) {
        return Status::QuorumFailed("insufficient replicas configured for delete quorum");
    }

    Request req{"REPL_DELETE", {key, std::to_string(ts)}};
    size_t acks = 0;
    for (const auto& ep : replicas) {
        auto res = call_with_retry(ep, req);
        if (res.ok() && res.value().status == StatusCode::OK) {
            ++acks;
        } else {
            recovery_mgr_.record_hint(ep.node_id, Hint{true, key, Value{}, ts});
        }
    }

    if (metrics_) {
        metrics_->inc_deletes();
    }
    if (acks >= config_.write_quorum) {
        return Status::Ok();
    }
    return Status::QuorumFailed(
        "delete quorum failed: acks=" + std::to_string(acks) +
        " required=" + std::to_string(config_.write_quorum));
}

Result<std::optional<Record>> ReplicationManager::quorum_read_record(const Key& key) {
    if (key.empty()) {
        return Status::InvalidArgument("key must not be empty");
    }
    auto replicas = node_mgr_.preference_list(key, config_.replication_factor);
    if (replicas.size() < config_.read_quorum) {
        return Status::QuorumFailed("insufficient replicas configured for read quorum");
    }

    Request req{"REPL_GET", {key}};
    std::vector<ReplicaReadResult> responses;
    responses.reserve(replicas.size());

    for (const auto& ep : replicas) {
        auto res = call_with_retry(ep, req);
        if (!res.ok() || res.value().status != StatusCode::OK || res.value().items.size() < 3) {
            continue;
        }
        ReplicaReadResult rr;
        rr.endpoint = ep;
        const std::string& state = res.value().items[0];
        if (state == "LIVE") {
            rr.found = true;
            rr.tombstone = false;
        } else if (state == "TOMBSTONE") {
            rr.found = true;
            rr.tombstone = true;
        } else {
            rr.found = false;
        }
        try {
            rr.timestamp = static_cast<Timestamp>(std::stoull(res.value().items[1]));
        } catch (...) {
            rr.timestamp = 0;
        }
        rr.value = res.value().items[2];
        responses.push_back(std::move(rr));
    }

    if (responses.size() < config_.read_quorum) {
        return Status::QuorumFailed(
            "read quorum failed: responses=" + std::to_string(responses.size()) +
            " required=" + std::to_string(config_.read_quorum));
    }

    // Last-Write-Wins resolution across responding replicas
    const ReplicaReadResult* winner = nullptr;
    for (const auto& rr : responses) {
        if (!rr.found) {
            continue;
        }
        if (!winner || rr.timestamp > winner->timestamp) {
            winner = &rr;
        }
    }

    if (!winner) {
        return std::optional<Record>{std::nullopt};
    }

    // Read repair: push winner version to any responding stale or missing replica
    if (config_.enable_read_repair) {
        for (const auto& rr : responses) {
            if (!rr.found || rr.timestamp < winner->timestamp) {
                Request repair_req =
                    winner->tombstone
                        ? Request{"REPL_DELETE", {key, std::to_string(winner->timestamp)}}
                        : Request{"REPL_PUT",
                                  {key, winner->value, std::to_string(winner->timestamp)}};
                auto rep = TcpClient::call(
                    rr.endpoint.host, rr.endpoint.port, repair_req, config_.rpc_timeout_ms);
                if (rep.ok() && rep.value().status == StatusCode::OK && metrics_) {
                    metrics_->inc_read_repairs();
                }
            }
        }
    }

    Record rec;
    rec.key = key;
    rec.value = winner->value;
    rec.timestamp = winner->timestamp;
    rec.tombstone = winner->tombstone;
    return std::optional<Record>{std::move(rec)};
}

Result<Value> ReplicationManager::replicated_get(const Key& key) {
    if (metrics_) {
        metrics_->inc_gets();
    }
    auto res = quorum_read_record(key);
    if (!res.ok()) {
        return res.status();
    }
    if (!res.value().has_value() || res.value()->tombstone) {
        return Status::NotFound("key not found: " + key);
    }
    return res.value()->value;
}

Result<bool> ReplicationManager::replicated_exists(const Key& key) {
    if (metrics_) {
        metrics_->inc_exists();
    }
    auto res = quorum_read_record(key);
    if (!res.ok()) {
        return res.status();
    }
    return res.value().has_value() && !res.value()->tombstone;
}

Status ReplicationManager::replicated_update(const Key& key, const Value& value) {
    auto existing = quorum_read_record(key);
    if (!existing.ok()) {
        return existing.status();
    }
    if (!existing.value().has_value() || existing.value()->tombstone) {
        return Status::NotFound("cannot update non-existent key: " + key);
    }
    if (metrics_) {
        metrics_->inc_updates();
    }
    return replicated_put(key, value);
}

Result<std::vector<KeyValue>> ReplicationManager::scatter_gather_kv(
    const Request& req, size_t limit) {
    auto all = node_mgr_.all_node_health();
    std::unordered_map<Key, KeyValue> merged;
    size_t responded = 0;

    for (const auto& nh : all) {
        auto res = call_with_retry(nh.endpoint, req);
        if (!res.ok() || res.value().status != StatusCode::OK) {
            continue;
        }
        ++responded;
        const auto& items = res.value().items;
        for (size_t i = 0; i + 2 < items.size(); i += 3) {
            KeyValue kv;
            kv.key = items[i];
            kv.value = items[i + 1];
            try {
                kv.timestamp = static_cast<Timestamp>(std::stoull(items[i + 2]));
            } catch (...) {
                kv.timestamp = 0;
            }
            auto it = merged.find(kv.key);
            if (it == merged.end() || kv.timestamp > it->second.timestamp) {
                merged[kv.key] = std::move(kv);
            }
        }
    }

    if (responded < config_.read_quorum) {
        return Status::QuorumFailed("scatter-gather read quorum failed");
    }

    std::vector<KeyValue> out;
    out.reserve(merged.size());
    for (auto& [k, kv] : merged) {
        out.push_back(std::move(kv));
    }
    std::sort(out.begin(), out.end(), [](const KeyValue& a, const KeyValue& b) {
        return a.key < b.key;
    });
    if (out.size() > limit) {
        out.resize(limit);
    }
    return out;
}

Result<std::vector<KeyValue>> ReplicationManager::distributed_scan_prefix(
    const std::string& prefix, size_t limit) {
    if (metrics_) {
        metrics_->inc_scans();
    }
    return scatter_gather_kv(Request{"SCAN", {prefix}}, limit);
}

Result<std::vector<KeyValue>> ReplicationManager::distributed_range_query(
    const Key& start_key, const Key& end_key, size_t limit) {
    if (end_key < start_key) {
        return Status::InvalidArgument("end_key must be >= start_key");
    }
    if (metrics_) {
        metrics_->inc_queries();
    }
    return scatter_gather_kv(Request{"QUERY_RANGE", {start_key, end_key}}, limit);
}

Result<std::vector<KeyValue>> ReplicationManager::distributed_query_index(
    const std::string& field, const std::string& value, size_t limit) {
    if (field.empty()) {
        return Status::InvalidArgument("field must not be empty");
    }
    if (metrics_) {
        metrics_->inc_queries();
    }
    return scatter_gather_kv(Request{"QUERY_INDEX", {field, value}}, limit);
}

}  // namespace atlas
