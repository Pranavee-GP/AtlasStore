#include "atlas/storage/buffer_pool.hpp"

namespace atlas {

BufferPool::BufferPool(size_t capacity_blocks, MetricsCollector* metrics)
    : cache_(capacity_blocks), metrics_(metrics) {}

BlockBuffer BufferPool::get(uint64_t table_id, uint64_t block_offset) {
    std::lock_guard<std::mutex> lock(mu_);
    uint64_t key = pack_key(table_id, block_offset);
    auto found = cache_.get(key);
    if (found.has_value()) {
        if (metrics_) {
            metrics_->inc_cache_hits();
        }
        return *found;
    }
    if (metrics_) {
        metrics_->inc_cache_misses();
    }
    return nullptr;
}

void BufferPool::put(uint64_t table_id, uint64_t block_offset, BlockBuffer data) {
    if (!data) {
        return;
    }
    std::lock_guard<std::mutex> lock(mu_);
    uint64_t key = pack_key(table_id, block_offset);
    cache_.put(key, std::move(data));
    auto* keys = table_keys_.get(table_id);
    if (keys) {
        keys->push_back(key);
    } else {
        table_keys_.put(table_id, std::vector<uint64_t>{key});
    }
}

void BufferPool::invalidate_table(uint64_t table_id) {
    std::lock_guard<std::mutex> lock(mu_);
    auto* keys = table_keys_.get(table_id);
    if (!keys) {
        return;
    }
    for (uint64_t k : *keys) {
        cache_.erase(k);
    }
    table_keys_.erase(table_id);
}

void BufferPool::clear() {
    std::lock_guard<std::mutex> lock(mu_);
    cache_.clear();
    table_keys_.clear();
}

BufferPoolStats BufferPool::stats() const {
    std::lock_guard<std::mutex> lock(mu_);
    BufferPoolStats s;
    s.size = cache_.size();
    s.capacity = cache_.capacity();
    s.hits = cache_.hits();
    s.misses = cache_.misses();
    s.evictions = cache_.evictions();
    s.hit_ratio = cache_.hit_ratio();
    return s;
}

}  // namespace atlas
