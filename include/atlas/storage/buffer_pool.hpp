#pragma once

#include "atlas/common/metrics.hpp"
#include "atlas/ds/lru_cache.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <vector>

namespace atlas {

struct BlockKey {
    uint64_t table_id = 0;
    uint64_t block_offset = 0;

    bool operator==(const BlockKey& other) const noexcept {
        return table_id == other.table_id && block_offset == other.block_offset;
    }
};

struct BlockKeyHash {
    size_t operator()(const BlockKey& k) const noexcept {
        uint64_t h = k.table_id * 0x9e3779b97f4a7c15ULL ^ (k.block_offset + 0xbf58476d1ce4e5b9ULL);
        h ^= h >> 33U;
        h *= 0xff51afd7ed558ccdULL;
        h ^= h >> 33U;
        return static_cast<size_t>(h);
    }
};

using BlockBuffer = std::shared_ptr<const std::vector<uint8_t>>;

struct BufferPoolStats {
    size_t size = 0;
    size_t capacity = 0;
    uint64_t hits = 0;
    uint64_t misses = 0;
    uint64_t evictions = 0;
    double hit_ratio = 0.0;
};

// Abstract buffer pool interface allowing interchangeable eviction policies.
class IBufferPool {
public:
    virtual ~IBufferPool() = default;
    virtual BlockBuffer get(uint64_t table_id, uint64_t block_offset) = 0;
    virtual void put(uint64_t table_id, uint64_t block_offset, BlockBuffer data) = 0;
    virtual void invalidate_table(uint64_t table_id) = 0;
    virtual void clear() = 0;
    virtual BufferPoolStats stats() const = 0;
};

// Thread-safe LRU Buffer Pool caching immutable SSTable data blocks in memory.
class BufferPool : public IBufferPool {
public:
    explicit BufferPool(size_t capacity_blocks, MetricsCollector* metrics = nullptr);

    BlockBuffer get(uint64_t table_id, uint64_t block_offset) override;
    void put(uint64_t table_id, uint64_t block_offset, BlockBuffer data) override;
    void invalidate_table(uint64_t table_id) override;
    void clear() override;
    BufferPoolStats stats() const override;

private:
    static uint64_t pack_key(uint64_t table_id, uint64_t block_offset) noexcept {
        return (table_id << 40U) ^ (block_offset & 0xFFFFFFFFFFULL);
    }

    mutable std::mutex mu_;
    LruCache<uint64_t, BlockBuffer> cache_;
    HashMap<uint64_t, std::vector<uint64_t>> table_keys_;
    MetricsCollector* metrics_;
};

}  // namespace atlas
