#include "atlas/distributed/recovery_manager.hpp"
#include "atlas/network/tcp_client.hpp"

#include <algorithm>
#include <unordered_map>

namespace atlas {

RecoveryManager::RecoveryManager(
    NodeManager& node_mgr, int rpc_timeout_ms, MetricsCollector* metrics)
    : node_mgr_(node_mgr), rpc_timeout_ms_(rpc_timeout_ms), metrics_(metrics) {}

void RecoveryManager::record_hint(const std::string& target_node_id, Hint hint) {
    std::lock_guard<std::mutex> lock(mu_);
    hints_[target_node_id].push_back(std::move(hint));
}

size_t RecoveryManager::pending_hints(const std::string& target_node_id) const {
    std::lock_guard<std::mutex> lock(mu_);
    auto it = hints_.find(target_node_id);
    return it == hints_.end() ? 0 : it->second.size();
}

Result<size_t> RecoveryManager::replay_hints(const std::string& target_node_id) {
    auto ep = node_mgr_.get_endpoint(target_node_id);
    if (!ep.has_value()) {
        return Status::NotFound("unknown target node: " + target_node_id);
    }

    std::vector<Hint> batch;
    {
        std::lock_guard<std::mutex> lock(mu_);
        auto it = hints_.find(target_node_id);
        if (it == hints_.end() || it->second.empty()) {
            return static_cast<size_t>(0);
        }
        batch = std::move(it->second);
        it->second.clear();
    }

    TcpClient client;
    Status conn = client.connect(ep->host, ep->port, rpc_timeout_ms_);
    if (!conn.ok()) {
        std::lock_guard<std::mutex> lock(mu_);
        auto& q = hints_[target_node_id];
        q.insert(q.begin(), std::make_move_iterator(batch.begin()), std::make_move_iterator(batch.end()));
        return conn;
    }

    size_t replayed = 0;
    std::vector<Hint> remaining;
    for (size_t i = 0; i < batch.size(); ++i) {
        const auto& h = batch[i];
        Request req;
        if (h.is_delete) {
            req = Request{"REPL_DELETE", {h.key, std::to_string(h.timestamp)}};
        } else {
            req = Request{"REPL_PUT", {h.key, h.value, std::to_string(h.timestamp)}};
        }
        auto res = client.send_request(req, rpc_timeout_ms_);
        if (res.ok() && res.value().status == StatusCode::OK) {
            ++replayed;
        } else {
            // Re-queue current and remaining hints if connection dropped
            for (size_t j = i; j < batch.size(); ++j) {
                remaining.push_back(std::move(batch[j]));
            }
            break;
        }
    }

    if (!remaining.empty()) {
        std::lock_guard<std::mutex> lock(mu_);
        auto& q = hints_[target_node_id];
        q.insert(
            q.begin(),
            std::make_move_iterator(remaining.begin()),
            std::make_move_iterator(remaining.end()));
    }

    if (metrics_ && replayed > 0) {
        metrics_->inc_hints_replayed(replayed);
    }
    return replayed;
}

Result<size_t> RecoveryManager::sync_replica_from_peers(const std::string& target_node_id) {
    auto target_ep = node_mgr_.get_endpoint(target_node_id);
    if (!target_ep.has_value()) {
        return Status::NotFound("unknown target node: " + target_node_id);
    }

    auto peers = node_mgr_.all_node_health();
    std::unordered_map<Key, Record> latest_for_target;
    const size_t rf = node_mgr_.replication_factor();

    for (const auto& peer : peers) {
        if (peer.endpoint.node_id == target_node_id || !peer.healthy) {
            continue;
        }
        auto exp_res = TcpClient::call(
            peer.endpoint.host, peer.endpoint.port, Request{"SYNC_EXPORT", {}}, rpc_timeout_ms_);
        if (!exp_res.ok() || exp_res.value().status != StatusCode::OK) {
            continue;
        }
        const auto& items = exp_res.value().items;
        for (size_t i = 0; i + 3 < items.size(); i += 4) {
            Record rec;
            rec.key = items[i];
            rec.value = items[i + 1];
            try {
                rec.timestamp = static_cast<Timestamp>(std::stoull(items[i + 2]));
            } catch (...) {
                continue;
            }
            rec.tombstone = (items[i + 3] == "1");

            // Check whether target_node_id owns a replica for rec.key
            auto pref = node_mgr_.preference_list(rec.key, rf);
            bool belongs_to_target = std::any_of(
                pref.begin(), pref.end(), [&](const NodeEndpoint& ep) {
                    return ep.node_id == target_node_id;
                });
            if (!belongs_to_target) {
                continue;
            }

            auto it = latest_for_target.find(rec.key);
            if (it == latest_for_target.end() || rec.timestamp > it->second.timestamp) {
                latest_for_target[rec.key] = std::move(rec);
            }
        }
    }

    if (latest_for_target.empty()) {
        return static_cast<size_t>(0);
    }

    TcpClient target_client;
    Status conn = target_client.connect(target_ep->host, target_ep->port, rpc_timeout_ms_);
    if (!conn.ok()) {
        return conn;
    }

    size_t synced = 0;
    for (const auto& [k, rec] : latest_for_target) {
        Request req = rec.tombstone
                          ? Request{"REPL_DELETE", {rec.key, std::to_string(rec.timestamp)}}
                          : Request{"REPL_PUT", {rec.key, rec.value, std::to_string(rec.timestamp)}};
        auto res = target_client.send_request(req, rpc_timeout_ms_);
        if (res.ok() && res.value().status == StatusCode::OK) {
            ++synced;
        }
    }
    return synced;
}

Result<RecoveryReport> RecoveryManager::recover_node(const std::string& target_node_id) {
    RecoveryReport report;
    auto hint_res = replay_hints(target_node_id);
    if (hint_res.ok()) {
        report.hints_replayed = hint_res.value();
    } else {
        ++report.failures;
    }

    auto sync_res = sync_replica_from_peers(target_node_id);
    if (sync_res.ok()) {
        report.records_synced = sync_res.value();
    } else {
        ++report.failures;
    }
    return report;
}

}  // namespace atlas
