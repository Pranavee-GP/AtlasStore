#pragma once

#include "atlas/common/config.hpp"
#include "atlas/common/metrics.hpp"
#include "atlas/common/status.hpp"
#include "atlas/common/types.hpp"
#include "atlas/distributed/node_manager.hpp"
#include "atlas/distributed/recovery_manager.hpp"
#include "atlas/network/protocol.hpp"

#include <limits>
#include <optional>
#include <string>
#include <vector>

namespace atlas {

// Implements Dynamo-style tunable quorum replication (N, W, R), timeout/retry RPCs,
// hinted handoff recording, Last-Write-Wins (LWW) conflict resolution, and read repair.
class ReplicationManager {
public:
    ReplicationManager(
        ClusterConfig config,
        NodeManager& node_mgr,
        RecoveryManager& recovery_mgr,
        MetricsCollector* metrics = nullptr);

    Status replicated_put(const Key& key, const Value& value);
    Status replicated_update(const Key& key, const Value& value);
    Status replicated_delete(const Key& key);

    Result<Value> replicated_get(const Key& key);
    Result<bool> replicated_exists(const Key& key);

    Result<std::vector<KeyValue>> distributed_scan_prefix(
        const std::string& prefix,
        size_t limit = std::numeric_limits<size_t>::max());
    Result<std::vector<KeyValue>> distributed_range_query(
        const Key& start_key,
        const Key& end_key,
        size_t limit = std::numeric_limits<size_t>::max());
    Result<std::vector<KeyValue>> distributed_query_index(
        const std::string& field,
        const std::string& value,
        size_t limit = std::numeric_limits<size_t>::max());

private:
    struct ReplicaReadResult {
        NodeEndpoint endpoint;
        bool found = false;
        bool tombstone = false;
        Timestamp timestamp = 0;
        Value value;
    };

    Result<Response> call_with_retry(const NodeEndpoint& ep, const Request& req);
    Result<std::optional<Record>> quorum_read_record(const Key& key);
    Result<std::vector<KeyValue>> scatter_gather_kv(const Request& req, size_t limit);

    ClusterConfig config_;
    NodeManager& node_mgr_;
    RecoveryManager& recovery_mgr_;
    MetricsCollector* metrics_;
};

}  // namespace atlas
