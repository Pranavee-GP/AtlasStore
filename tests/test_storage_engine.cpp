#include "test_framework.hpp"

#include "atlas/storage/storage_engine.hpp"

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using namespace atlas;
namespace fs = std::filesystem;

namespace {

std::string make_temp_dir(const std::string& suffix) {
    std::string dir = "/tmp/atlas_test_" + suffix;
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    return dir;
}

}  // namespace

ATLAS_TEST(StorageCrudUpdateDeleteAndValidation) {
    StorageConfig cfg;
    cfg.data_dir = make_temp_dir("crud");
    cfg.wal_sync_policy = SyncPolicy::ALWAYS;

    StorageEngine engine(cfg);
    ASSERT_TRUE(engine.open().ok());

    // Input validation
    ASSERT_EQ(engine.put("", "v").code(), StatusCode::INVALID_ARGUMENT);
    ASSERT_EQ(engine.get("").status().code(), StatusCode::INVALID_ARGUMENT);
    ASSERT_EQ(engine.update("missing", "v").code(), StatusCode::NOT_FOUND);

    // PUT & GET & EXISTS
    ASSERT_TRUE(engine.put("k1", "v1").ok());
    ASSERT_TRUE(engine.exists("k1").value());
    ASSERT_FALSE(engine.exists("k2").value());
    ASSERT_EQ(engine.get("k1").value(), "v1");

    // UPDATE existing
    ASSERT_TRUE(engine.update("k1", "v1_updated").ok());
    ASSERT_EQ(engine.get("k1").value(), "v1_updated");

    // DELETE
    ASSERT_TRUE(engine.del("k1").ok());
    ASSERT_FALSE(engine.exists("k1").value());
    ASSERT_EQ(engine.get("k1").status().code(), StatusCode::NOT_FOUND);
    ASSERT_EQ(engine.update("k1", "again").code(), StatusCode::NOT_FOUND);

    engine.close();
}

ATLAS_TEST(StorageFlushSstableCompactionAndBufferPool) {
    StorageConfig cfg;
    cfg.data_dir = make_temp_dir("compaction");
    cfg.memtable_max_bytes = 2048;       // force frequent flushes
    cfg.compaction_trigger_tables = 3;   // trigger compaction at 3 SSTables
    cfg.buffer_pool_capacity = 64;
    cfg.sstable_sparse_interval = 4;
    cfg.wal_sync_policy = SyncPolicy::BATCH;

    StorageEngine engine(cfg);
    ASSERT_TRUE(engine.open().ok());

    // Write 300 keys across multiple flushes
    for (int i = 0; i < 300; ++i) {
        std::string k = "item:" + std::string(4 - std::to_string(i).size(), '0') + std::to_string(i);
        std::string v = "payload_v1_" + std::to_string(i) + "_padding_data";
        ASSERT_TRUE(engine.put(k, v).ok());
    }

    // Overwrite even keys and delete multiples of 5
    for (int i = 0; i < 300; i += 2) {
        std::string k = "item:" + std::string(4 - std::to_string(i).size(), '0') + std::to_string(i);
        ASSERT_TRUE(engine.put(k, "payload_v2_" + std::to_string(i)).ok());
    }
    for (int i = 0; i < 300; i += 5) {
        std::string k = "item:" + std::string(4 - std::to_string(i).size(), '0') + std::to_string(i);
        ASSERT_TRUE(engine.del(k).ok());
    }

    ASSERT_TRUE(engine.flush().ok());
    ASSERT_TRUE(engine.compact().ok());

    auto st = engine.stats();
    ASSERT_TRUE(st.metrics.memtable_flushes >= 1);
    ASSERT_TRUE(st.metrics.compactions >= 1);
    ASSERT_TRUE(st.sstable_count <= 1);

    // Query twice to exercise BufferPool hits and Bloom filter rejections
    for (int round = 0; round < 2; ++round) {
        for (int i = 0; i < 300; ++i) {
            std::string k =
                "item:" + std::string(4 - std::to_string(i).size(), '0') + std::to_string(i);
            auto res = engine.get(k);
            if (i % 5 == 0) {
                ASSERT_EQ(res.status().code(), StatusCode::NOT_FOUND);
            } else if (i % 2 == 0) {
                ASSERT_TRUE(res.ok());
                ASSERT_EQ(res.value(), "payload_v2_" + std::to_string(i));
            } else {
                ASSERT_TRUE(res.ok());
                ASSERT_EQ(res.value(), "payload_v1_" + std::to_string(i) + "_padding_data");
            }
        }
    }

    // Absent keys should trigger Bloom filter rejections
    for (int i = 0; i < 50; ++i) {
        ASSERT_EQ(engine.get("absent_key_" + std::to_string(i)).status().code(), StatusCode::NOT_FOUND);
    }

    auto st_after = engine.stats();
    ASSERT_TRUE(st_after.buffer_pool.hits > 0);
    ASSERT_TRUE(st_after.buffer_pool.hit_ratio > 0.4);
    ASSERT_TRUE(st_after.metrics.bloom_rejections >= 40);

    // Reopen from disk and verify identical state
    engine.close();
    StorageEngine reopened(cfg);
    ASSERT_TRUE(reopened.open().ok());
    for (int i = 0; i < 300; ++i) {
        std::string k =
            "item:" + std::string(4 - std::to_string(i).size(), '0') + std::to_string(i);
        auto res = reopened.get(k);
        if (i % 5 == 0) {
            ASSERT_EQ(res.status().code(), StatusCode::NOT_FOUND);
        } else if (i % 2 == 0) {
            ASSERT_EQ(res.value(), "payload_v2_" + std::to_string(i));
        } else {
            ASSERT_EQ(res.value(), "payload_v1_" + std::to_string(i) + "_padding_data");
        }
    }
}

ATLAS_TEST(StorageScanRangeAndSecondaryIndexQuery) {
    StorageConfig cfg;
    cfg.data_dir = make_temp_dir("queries");
    cfg.memtable_max_bytes = 2048;

    StorageEngine engine(cfg);
    ASSERT_TRUE(engine.open().ok());

    ASSERT_TRUE(engine.put("emp:001", "team=storage;role=sde;level=L5").ok());
    ASSERT_TRUE(engine.put("emp:002", "team=storage;role=principal;level=L7").ok());
    ASSERT_TRUE(engine.put("emp:003", R"({"team":"networking","role":"sde","level":"L5"})").ok());
    ASSERT_TRUE(engine.put("emp:004", "team=storage;role=sde;level=L4").ok());
    ASSERT_TRUE(engine.put("dept:001", "name=storage").ok());

    ASSERT_TRUE(engine.flush().ok());

    // Update emp:004 to a new team and delete emp:001
    ASSERT_TRUE(engine.update("emp:004", "team=compute;role=sde;level=L5").ok());
    ASSERT_TRUE(engine.del("emp:001").ok());

    // Prefix scan across MemTable + SSTable
    auto emps = engine.scan_prefix("emp:");
    ASSERT_TRUE(emps.ok());
    ASSERT_EQ(emps.value().size(), 3U);
    ASSERT_EQ(emps.value()[0].key, "emp:002");
    ASSERT_EQ(emps.value()[1].key, "emp:003");
    ASSERT_EQ(emps.value()[2].key, "emp:004");

    // Range query
    auto range = engine.range_query("emp:002", "emp:003");
    ASSERT_TRUE(range.ok());
    ASSERT_EQ(range.value().size(), 2U);

    // Secondary index query: team=storage should only return emp:002
    auto storage_team = engine.query_index("team", "storage");
    ASSERT_TRUE(storage_team.ok());
    ASSERT_EQ(storage_team.value().size(), 1U);
    ASSERT_EQ(storage_team.value()[0].key, "emp:002");

    // Secondary index query: role=sde should return emp:003 and emp:004
    auto sdes = engine.query_index("role", "sde");
    ASSERT_TRUE(sdes.ok());
    ASSERT_EQ(sdes.value().size(), 2U);
    ASSERT_EQ(sdes.value()[0].key, "emp:003");
    ASSERT_EQ(sdes.value()[1].key, "emp:004");

    // Close and reopen: secondary index must rebuild accurately from SSTable + WAL
    engine.close();
    StorageEngine reopened(cfg);
    ASSERT_TRUE(reopened.open().ok());

    auto rebuilt_sdes = reopened.query_index("role", "sde");
    ASSERT_TRUE(rebuilt_sdes.ok());
    ASSERT_EQ(rebuilt_sdes.value().size(), 2U);
    ASSERT_EQ(rebuilt_sdes.value()[0].key, "emp:003");
    ASSERT_EQ(rebuilt_sdes.value()[1].key, "emp:004");
}

ATLAS_TEST_MAIN()
