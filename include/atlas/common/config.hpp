#pragma once

#include "atlas/common/status.hpp"
#include "atlas/common/types.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace atlas {

struct StorageConfig {
    std::string data_dir = "./data/atlas";
    size_t memtable_max_bytes = 256 * 1024;       // 256 KiB flush threshold
    size_t buffer_pool_capacity = 256;            // 256 cached blocks
    size_t compaction_trigger_tables = 4;         // compact when >= 4 SSTables exist
    size_t sstable_sparse_interval = 16;          // sparse index entry every 16 keys
    double bloom_false_positive_rate = 0.01;      // 1% target FPR
    SyncPolicy wal_sync_policy = SyncPolicy::BATCH;
    size_t wal_batch_sync_ops = 32;               // fsync every N ops in BATCH mode
    size_t max_key_bytes = 4 * 1024;              // 4 KiB max key size
    size_t max_value_bytes = 1024 * 1024;         // 1 MiB max value size

    Status validate() const {
        if (data_dir.empty()) {
            return Status::InvalidArgument("data_dir must not be empty");
        }
        if (memtable_max_bytes < 1024) {
            return Status::InvalidArgument("memtable_max_bytes must be >= 1024");
        }
        if (buffer_pool_capacity == 0) {
            return Status::InvalidArgument("buffer_pool_capacity must be >= 1");
        }
        if (compaction_trigger_tables < 2) {
            return Status::InvalidArgument("compaction_trigger_tables must be >= 2");
        }
        if (sstable_sparse_interval == 0) {
            return Status::InvalidArgument("sstable_sparse_interval must be >= 1");
        }
        if (bloom_false_positive_rate <= 0.0 || bloom_false_positive_rate >= 1.0) {
            return Status::InvalidArgument("bloom_false_positive_rate must be in (0, 1)");
        }
        return Status::Ok();
    }
};

struct ServerConfig {
    std::string host = "127.0.0.1";
    uint16_t port = 7001;
    size_t worker_threads = 4;
    size_t max_queue_size = 1024;
    size_t max_connections = 128;
    int io_timeout_ms = 5000;
};

struct NodeEndpoint {
    std::string node_id;
    std::string host = "127.0.0.1";
    uint16_t port = 7001;
};

struct NodeConfig {
    std::string node_id = "node1";
    ServerConfig server;
    StorageConfig storage;
};

struct ClusterConfig {
    std::vector<NodeEndpoint> nodes;
    size_t virtual_nodes_per_node = 64;
    size_t replication_factor = 3;
    size_t write_quorum = 2;
    size_t read_quorum = 2;
    int rpc_timeout_ms = 1500;
    int max_retries = 2;
    int health_check_interval_ms = 1000;
    bool enable_read_repair = true;

    Status validate() const {
        if (nodes.empty()) {
            return Status::InvalidArgument("cluster must contain at least one node");
        }
        if (replication_factor == 0 || replication_factor > nodes.size()) {
            return Status::InvalidArgument("replication_factor must be in [1, num_nodes]");
        }
        if (write_quorum == 0 || write_quorum > replication_factor) {
            return Status::InvalidArgument("write_quorum must be in [1, replication_factor]");
        }
        if (read_quorum == 0 || read_quorum > replication_factor) {
            return Status::InvalidArgument("read_quorum must be in [1, replication_factor]");
        }
        if (virtual_nodes_per_node == 0) {
            return Status::InvalidArgument("virtual_nodes_per_node must be >= 1");
        }
        return Status::Ok();
    }
};

}  // namespace atlas
