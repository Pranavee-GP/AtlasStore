#pragma once

#include "atlas/common/metrics.hpp"
#include "atlas/common/status.hpp"
#include "atlas/common/types.hpp"
#include "atlas/ds/bloom_filter.hpp"
#include "atlas/storage/buffer_pool.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace atlas {

struct SparseIndexEntry {
    Key first_key;
    uint64_t block_offset = 0;
    uint32_t block_size = 0;
};

struct SSTableMeta {
    uint64_t table_id = 0;
    std::string path;
    uint64_t entry_count = 0;
    Timestamp min_ts = 0;
    Timestamp max_ts = 0;
    uint64_t file_size = 0;
};

// Writes sorted records to an immutable binary SSTable file with sparse block index,
// serialized Bloom filter, and CRC-protected footer via atomic temp-file + fsync + rename.
class SSTableWriter {
public:
    static constexpr uint32_t kFooterMagic = 0x41545353U;  // "ATSS"
    static constexpr size_t kFooterSize = 64;

    static Result<SSTableMeta> write(
        uint64_t table_id,
        const std::string& final_path,
        const std::vector<Record>& sorted_records,
        size_t sparse_interval = 16,
        double bloom_fpr = 0.01);
};

// Thread-safe reader for an immutable SSTable file using pread(), Bloom filter rejection,
// sparse index binary search, and BufferPool block caching.
class SSTableReader {
public:
    ~SSTableReader();

    SSTableReader(const SSTableReader&) = delete;
    SSTableReader& operator=(const SSTableReader&) = delete;

    static Result<std::shared_ptr<SSTableReader>> open(
        uint64_t table_id,
        const std::string& path,
        IBufferPool* buffer_pool = nullptr,
        MetricsCollector* metrics = nullptr);

    Result<std::optional<Record>> get(const Key& key) const;
    Result<std::vector<Record>> read_all(bool use_cache = false) const;
    Result<std::vector<Record>> scan_prefix(const std::string& prefix) const;
    Result<std::vector<Record>> range_query(const Key& start_key, const Key& end_key) const;

    const SSTableMeta& meta() const noexcept { return meta_; }
    uint64_t table_id() const noexcept { return meta_.table_id; }
    const std::string& path() const noexcept { return meta_.path; }
    size_t block_count() const noexcept { return sparse_index_.size(); }

private:
    SSTableReader() = default;

    Result<BlockBuffer> load_block(size_t block_idx, bool use_cache = true) const;
    static Result<std::vector<Record>> decode_block(const uint8_t* data, size_t len);
    Status pread_exact(uint64_t offset, uint8_t* buf, size_t len) const;

    int fd_ = -1;
    SSTableMeta meta_;
    std::vector<SparseIndexEntry> sparse_index_;
    BloomFilter bloom_filter_;
    IBufferPool* buffer_pool_ = nullptr;
    MetricsCollector* metrics_ = nullptr;
};

}  // namespace atlas
