#pragma once

#include "atlas/common/config.hpp"
#include "atlas/common/metrics.hpp"
#include "atlas/common/status.hpp"
#include "atlas/common/types.hpp"
#include "atlas/distributed/node_manager.hpp"
#include "atlas/distributed/recovery_manager.hpp"
#include "atlas/distributed/replication_manager.hpp"
#include "atlas/network/request_handler.hpp"

#include <limits>
#include <memory>
#include <string>
#include <vector>

namespace atlas {

// Distributed coordinator routing client requests across storage nodes using
// ConsistentHashRing, ReplicationManager (quorum N/W/R), and RecoveryManager.
class ClusterRouter : public IRequestHandler {
public:
    explicit ClusterRouter(ClusterConfig config);
    ~ClusterRouter() override;

    ClusterRouter(const ClusterRouter&) = delete;
    ClusterRouter& operator=(const ClusterRouter&) = delete;

    Status start();
    void stop();

    // Direct SDK methods
    Status put(const Key& key, const Value& value);
    Result<Value> get(const Key& key);
    Status update(const Key& key, const Value& value);
    Status del(const Key& key);
    Result<bool> exists(const Key& key);

    Result<std::vector<KeyValue>> scan_prefix(
        const std::string& prefix,
        size_t limit = std::numeric_limits<size_t>::max());
    Result<std::vector<KeyValue>> range_query(
        const Key& start_key,
        const Key& end_key,
        size_t limit = std::numeric_limits<size_t>::max());
    Result<std::vector<KeyValue>> query_index(
        const std::string& field,
        const std::string& value,
        size_t limit = std::numeric_limits<size_t>::max());

    // Polymorphic network handler entry point
    Response handle(const Request& req) override;

    void check_health_now();
    Result<RecoveryReport> recover_node(const std::string& node_id);
    std::vector<NodeHealth> cluster_health() const;
    size_t pending_hints(const std::string& node_id) const;
    MetricsSnapshot metrics() const;

private:
    ClusterConfig config_;
    std::unique_ptr<MetricsCollector> metrics_;
    std::unique_ptr<NodeManager> node_mgr_;
    std::unique_ptr<RecoveryManager> recovery_mgr_;
    std::unique_ptr<ReplicationManager> repl_mgr_;
};

}  // namespace atlas
