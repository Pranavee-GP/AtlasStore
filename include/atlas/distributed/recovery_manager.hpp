#pragma once

#include "atlas/common/metrics.hpp"
#include "atlas/common/status.hpp"
#include "atlas/common/types.hpp"
#include "atlas/distributed/node_manager.hpp"

#include <cstddef>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace atlas {

struct Hint {
    bool is_delete = false;
    Key key;
    Value value;
    Timestamp timestamp = 0;
};

struct RecoveryReport {
    size_t hints_replayed = 0;
    size_t records_synced = 0;
    size_t failures = 0;
};

// Handles hinted handoff and anti-entropy peer replica synchronization when a node recovers.
class RecoveryManager {
public:
    RecoveryManager(
        NodeManager& node_mgr,
        int rpc_timeout_ms = 1500,
        MetricsCollector* metrics = nullptr);

    void record_hint(const std::string& target_node_id, Hint hint);
    size_t pending_hints(const std::string& target_node_id) const;

    Result<size_t> replay_hints(const std::string& target_node_id);
    Result<size_t> sync_replica_from_peers(const std::string& target_node_id);
    Result<RecoveryReport> recover_node(const std::string& target_node_id);

private:
    NodeManager& node_mgr_;
    int rpc_timeout_ms_;
    MetricsCollector* metrics_;

    mutable std::mutex mu_;
    std::unordered_map<std::string, std::vector<Hint>> hints_;
};

}  // namespace atlas
