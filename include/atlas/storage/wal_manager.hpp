#pragma once

#include "atlas/common/metrics.hpp"
#include "atlas/common/status.hpp"
#include "atlas/common/types.hpp"

#include <cstdint>
#include <functional>
#include <mutex>
#include <string>

namespace atlas {

enum class WalOp : uint8_t {
    PUT = 1,
    DELETE = 2
};

struct WalRecord {
    Lsn lsn = 0;
    WalOp op = WalOp::PUT;
    Timestamp timestamp = 0;
    Key key;
    Value value;
};

struct WalRecoveryStats {
    size_t valid_records = 0;
    size_t truncated_bytes = 0;
    Lsn last_lsn = 0;
    bool had_corrupt_tail = false;
};

// Append-only Write-Ahead Log with IEEE CRC-32 checksums, configurable fsync durability,
// and crash-safe recovery with corrupt-tail truncation.
class WALManager {
public:
    static constexpr uint32_t kWalMagic = 0x4154574CU;  // "ATWL"
    static constexpr size_t kHeaderSize = 33;           // 4+4+8+1+8+4+4

    WALManager(
        std::string wal_path,
        SyncPolicy sync_policy = SyncPolicy::BATCH,
        size_t batch_sync_ops = 32,
        MetricsCollector* metrics = nullptr);

    ~WALManager();

    WALManager(const WALManager&) = delete;
    WALManager& operator=(const WALManager&) = delete;

    Status open();
    void close();

    // Replays all valid records in order, truncating any incomplete or corrupted trailing bytes.
    Result<WalRecoveryStats> replay(const std::function<void(const WalRecord&)>& on_record);

    // Appends a record to the WAL and applies the configured SyncPolicy.
    Result<Lsn> append(WalOp op, const Key& key, const Value& value, Timestamp ts);

    // Forces an immediate fsync to durable storage.
    Status sync();

    // Truncates WAL to 0 bytes after MemTable has been durably flushed to an SSTable.
    Status reset();

    Lsn last_lsn() const;
    const std::string& path() const noexcept { return path_; }

private:
    Status write_all(const uint8_t* data, size_t len);
    Status fsync_locked();

    std::string path_;
    SyncPolicy sync_policy_;
    size_t batch_sync_ops_;
    MetricsCollector* metrics_;

    mutable std::mutex mu_;
    int fd_ = -1;
    Lsn next_lsn_ = 1;
    size_t ops_since_sync_ = 0;
};

}  // namespace atlas
