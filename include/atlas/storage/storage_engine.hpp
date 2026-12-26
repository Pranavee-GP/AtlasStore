#pragma once

#include "atlas/common/config.hpp"
#include "atlas/common/metrics.hpp"
#include "atlas/common/status.hpp"
#include "atlas/common/types.hpp"
#include "atlas/storage/buffer_pool.hpp"
#include "atlas/storage/index_manager.hpp"
#include "atlas/storage/memtable.hpp"
#include "atlas/storage/sstable.hpp"
#include "atlas/storage/wal_manager.hpp"

#include <limits>
#include <memory>
#include <optional>
#include <shared_mutex>
#include <string>
#include <vector>

namespace atlas {

struct EngineStats {
    size_t memtable_entries = 0;
    size_t memtable_bytes = 0;
    size_t sstable_count = 0;
    size_t secondary_index_entries = 0;
    BufferPoolStats buffer_pool;
    WalRecoveryStats last_recovery;
    MetricsSnapshot metrics;
};

// Abstract storage engine interface decoupling database/network layers from storage internals.
class IStorageEngine {
public:
    virtual ~IStorageEngine() = default;

    virtual Status open() = 0;
    virtual void close() = 0;

    virtual Status put(const Key& key, const Value& value) = 0;
    virtual Status put_with_timestamp(const Key& key, const Value& value, Timestamp ts) = 0;
    virtual Status update(const Key& key, const Value& value) = 0;
    virtual Status del(const Key& key) = 0;
    virtual Status del_with_timestamp(const Key& key, Timestamp ts) = 0;

    virtual Result<Value> get(const Key& key) const = 0;
    virtual Result<std::optional<Record>> get_record(const Key& key) const = 0;
    virtual Result<bool> exists(const Key& key) const = 0;

    virtual Result<std::vector<KeyValue>> scan_prefix(
        const std::string& prefix,
        size_t limit = std::numeric_limits<size_t>::max()) const = 0;
    virtual Result<std::vector<KeyValue>> range_query(
        const Key& start_key,
        const Key& end_key,
        size_t limit = std::numeric_limits<size_t>::max()) const = 0;
    virtual Result<std::vector<KeyValue>> query_index(
        const std::string& field,
        const std::string& value,
        size_t limit = std::numeric_limits<size_t>::max()) const = 0;

    virtual Result<std::vector<Record>> export_all_records() const = 0;

    virtual Status flush() = 0;
    virtual Status compact() = 0;
    virtual EngineStats stats() const = 0;
};

// LSM-tree storage engine coordinating WALManager, MemTable, SSTables, CompactionManager,
// BufferPool, and IndexManager.
class StorageEngine : public IStorageEngine {
public:
    explicit StorageEngine(StorageConfig config, MetricsCollector* external_metrics = nullptr);
    ~StorageEngine() override;

    StorageEngine(const StorageEngine&) = delete;
    StorageEngine& operator=(const StorageEngine&) = delete;

    Status open() override;
    void close() override;

    Status put(const Key& key, const Value& value) override;
    Status put_with_timestamp(const Key& key, const Value& value, Timestamp ts) override;
    Status update(const Key& key, const Value& value) override;
    Status del(const Key& key) override;
    Status del_with_timestamp(const Key& key, Timestamp ts) override;

    Result<Value> get(const Key& key) const override;
    Result<std::optional<Record>> get_record(const Key& key) const override;
    Result<bool> exists(const Key& key) const override;

    Result<std::vector<KeyValue>> scan_prefix(
        const std::string& prefix,
        size_t limit = std::numeric_limits<size_t>::max()) const override;
    Result<std::vector<KeyValue>> range_query(
        const Key& start_key,
        const Key& end_key,
        size_t limit = std::numeric_limits<size_t>::max()) const override;
    Result<std::vector<KeyValue>> query_index(
        const std::string& field,
        const std::string& value,
        size_t limit = std::numeric_limits<size_t>::max()) const override;

    Result<std::vector<Record>> export_all_records() const override;

    Status flush() override;
    Status compact() override;
    EngineStats stats() const override;

private:
    Status validate_key(const Key& key) const;
    Status validate_value(const Value& value) const;

    Result<std::optional<Record>> get_record_locked(const Key& key) const;
    Status flush_locked();
    Status compact_locked();
    Status load_existing_sstables_locked();
    void rebuild_secondary_index_locked();
    std::string sstable_path(uint64_t table_id) const;

    StorageConfig config_;
    std::unique_ptr<MetricsCollector> owned_metrics_;
    MetricsCollector* metrics_ = nullptr;

    mutable std::shared_mutex rw_lock_;
    bool is_open_ = false;
    uint64_t next_table_id_ = 1;
    Timestamp max_ts_ = 0;
    WalRecoveryStats last_recovery_;

    std::unique_ptr<BufferPool> buffer_pool_;
    std::unique_ptr<WALManager> wal_;
    std::unique_ptr<MemTable> memtable_;
    std::unique_ptr<IndexManager> index_manager_;
    std::vector<std::shared_ptr<SSTableReader>> sstables_;  // newest first
};

}  // namespace atlas
