#pragma once

#include "atlas/common/config.hpp"
#include "atlas/common/metrics.hpp"
#include "atlas/common/status.hpp"
#include "atlas/common/types.hpp"
#include "atlas/storage/storage_engine.hpp"

#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace atlas {

// High-level Database facade coordinating storage operations via the IStorageEngine interface.
class Database {
public:
    explicit Database(StorageConfig config);
    Database(std::unique_ptr<IStorageEngine> engine, std::shared_ptr<MetricsCollector> metrics);
    ~Database();

    Database(const Database&) = delete;
    Database& operator=(const Database&) = delete;

    Status open();
    void close();

    Status put(const Key& key, const Value& value);
    Status put_with_timestamp(const Key& key, const Value& value, Timestamp ts);
    Result<Value> get(const Key& key) const;
    Result<std::optional<Record>> get_record(const Key& key) const;
    Status update(const Key& key, const Value& value);
    Status del(const Key& key);
    Status del_with_timestamp(const Key& key, Timestamp ts);
    Result<bool> exists(const Key& key) const;

    Result<std::vector<KeyValue>> scan_prefix(
        const std::string& prefix,
        size_t limit = std::numeric_limits<size_t>::max()) const;
    Result<std::vector<KeyValue>> range_query(
        const Key& start_key,
        const Key& end_key,
        size_t limit = std::numeric_limits<size_t>::max()) const;
    Result<std::vector<KeyValue>> query_index(
        const std::string& field,
        const std::string& value,
        size_t limit = std::numeric_limits<size_t>::max()) const;

    Result<std::vector<Record>> export_all_records() const;

    Status flush();
    Status compact();
    EngineStats stats() const;
    MetricsCollector& metrics() noexcept { return *metrics_; }
    const MetricsCollector& metrics() const noexcept { return *metrics_; }

private:
    std::shared_ptr<MetricsCollector> metrics_;
    std::unique_ptr<IStorageEngine> engine_;
};

}  // namespace atlas
