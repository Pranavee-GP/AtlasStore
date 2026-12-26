#include "test_framework.hpp"

#include "atlas/distributed/cluster_router.hpp"
#include "atlas/distributed/node.hpp"
#include "atlas/network/tcp_client.hpp"

#include <chrono>
#include <filesystem>
#include <memory>
#include <string>
#include <thread>
#include <vector>

using namespace atlas;
namespace fs = std::filesystem;

namespace {

std::string make_temp_dir(const std::string& suffix) {
    std::string dir = "/tmp/atlas_dist_" + suffix;
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    return dir;
}

NodeConfig make_node_cfg(const std::string& id, const std::string& base_dir, uint16_t port = 0) {
    NodeConfig cfg;
    cfg.node_id = id;
    cfg.server.host = "127.0.0.1";
    cfg.server.port = port;
    cfg.server.worker_threads = 4;
    cfg.server.io_timeout_ms = 2000;
    cfg.storage.data_dir = base_dir + "/" + id;
    cfg.storage.wal_sync_policy = SyncPolicy::BATCH;
    return cfg;
}

}  // namespace

ATLAS_TEST(ThreeNodeClusterQuorumFailureAndRecovery) {
    const std::string base = make_temp_dir("three_node");

    auto n1_cfg = make_node_cfg("node1", base);
    auto n2_cfg = make_node_cfg("node2", base);
    auto n3_cfg = make_node_cfg("node3", base);

    auto node1 = std::make_unique<Node>(n1_cfg);
    auto node2 = std::make_unique<Node>(n2_cfg);
    auto node3 = std::make_unique<Node>(n3_cfg);

    ASSERT_TRUE(node1->start().ok());
    ASSERT_TRUE(node2->start().ok());
    ASSERT_TRUE(node3->start().ok());

    const uint16_t p1 = node1->port();
    const uint16_t p2 = node2->port();
    const uint16_t p3 = node3->port();

    ClusterConfig ccfg;
    ccfg.nodes = {
        {"node1", "127.0.0.1", p1},
        {"node2", "127.0.0.1", p2},
        {"node3", "127.0.0.1", p3},
    };
    ccfg.virtual_nodes_per_node = 64;
    ccfg.replication_factor = 3;
    ccfg.write_quorum = 2;
    ccfg.read_quorum = 2;
    ccfg.rpc_timeout_ms = 500;
    ccfg.max_retries = 1;
    ccfg.health_check_interval_ms = 200;
    ccfg.enable_read_repair = true;

    ClusterRouter router(ccfg);
    ASSERT_TRUE(router.start().ok());

    // 1. Baseline writes with all 3 nodes UP
    for (int i = 0; i < 20; ++i) {
        std::string k = "acct:" + std::to_string(i);
        std::string v = "tier=gold;owner=u" + std::to_string(i);
        ASSERT_TRUE(router.put(k, v).ok());
    }
    for (int i = 0; i < 20; ++i) {
        auto g = router.get("acct:" + std::to_string(i));
        ASSERT_TRUE(g.ok());
        ASSERT_EQ(g.value(), "tier=gold;owner=u" + std::to_string(i));
    }

    auto scan_res = router.scan_prefix("acct:");
    ASSERT_TRUE(scan_res.ok());
    ASSERT_EQ(scan_res.value().size(), 20U);

    auto idx_res = router.query_index("tier", "gold");
    ASSERT_TRUE(idx_res.ok());
    ASSERT_EQ(idx_res.value().size(), 20U);

    // 2. Simulate Node 3 failure
    node3->stop();
    router.check_health_now();

    bool n3_down = false;
    for (const auto& h : router.cluster_health()) {
        if (h.endpoint.node_id == "node3") {
            n3_down = !h.healthy;
        }
    }
    ASSERT_TRUE(n3_down);

    // Writes and reads must STILL succeed with W=2, R=2 across node1 + node2
    for (int i = 20; i < 35; ++i) {
        ASSERT_TRUE(router.put("acct:" + std::to_string(i), "tier=platinum;seq=" + std::to_string(i)).ok());
    }
    ASSERT_TRUE(router.update("acct:0", "tier=vip;owner=u0").ok());
    ASSERT_TRUE(router.del("acct:1").ok());

    ASSERT_TRUE(router.pending_hints("node3") >= 17U);

    ASSERT_EQ(router.get("acct:0").value(), "tier=vip;owner=u0");
    ASSERT_EQ(router.get("acct:1").status().code(), StatusCode::NOT_FOUND);
    ASSERT_EQ(router.get("acct:34").value(), "tier=platinum;seq=34");

    // 3. Simulate Node 2 failure too -> only 1 node alive -> Quorum must FAIL
    node2->stop();
    ASSERT_EQ(router.put("acct:fail", "should_fail").code(), StatusCode::QUORUM_FAILED);
    ASSERT_EQ(router.get("acct:0").status().code(), StatusCode::QUORUM_FAILED);

    // 4. Restart Node 2 and Node 3 on their original ports and verify full recovery
    n2_cfg.server.port = p2;
    n3_cfg.server.port = p3;
    node2 = std::make_unique<Node>(n2_cfg);
    node3 = std::make_unique<Node>(n3_cfg);
    ASSERT_TRUE(node2->start().ok());
    ASSERT_TRUE(node3->start().ok());

    router.check_health_now();
    // Explicit recovery check guarantees deterministic synchronization before assertions
    auto rep = router.recover_node("node3");
    ASSERT_TRUE(rep.ok());
    ASSERT_EQ(router.pending_hints("node3"), 0U);

    // Verify directly against node3's local database that it caught up on missed keys
    ASSERT_EQ(node3->database().get("acct:0").value(), "tier=vip;owner=u0");
    ASSERT_EQ(node3->database().get("acct:1").status().code(), StatusCode::NOT_FOUND);
    ASSERT_EQ(node3->database().get("acct:34").value(), "tier=platinum;seq=34");

    // 5. Verify Read Repair: inject older version on node1 and newer on node2/node3
    ASSERT_TRUE(node1->database().put_with_timestamp("repair_key", "stale_val", 1000).ok());
    ASSERT_TRUE(node2->database().put_with_timestamp("repair_key", "fresh_val", 2000).ok());
    ASSERT_TRUE(node3->database().put_with_timestamp("repair_key", "fresh_val", 2000).ok());

    auto repaired = router.get("repair_key");
    ASSERT_TRUE(repaired.ok());
    ASSERT_EQ(repaired.value(), "fresh_val");
    ASSERT_TRUE(router.metrics().read_repairs >= 1U);
    ASSERT_EQ(node1->database().get("repair_key").value(), "fresh_val");

    router.stop();
    node1->stop();
    node2->stop();
    node3->stop();
}

ATLAS_TEST_MAIN()
