#pragma once

#include <atomic>
#include <cstdint>
#include <string>

namespace atlas {

struct MetricsSnapshot {
    uint64_t puts = 0;
    uint64_t gets = 0;
    uint64_t updates = 0;
    uint64_t deletes = 0;
    uint64_t exists = 0;
    uint64_t scans = 0;
    uint64_t queries = 0;
    uint64_t wal_writes = 0;
    uint64_t wal_syncs = 0;
    uint64_t memtable_flushes = 0;
    uint64_t compactions = 0;
    uint64_t bloom_rejections = 0;
    uint64_t cache_hits = 0;
    uint64_t cache_misses = 0;
    uint64_t active_connections = 0;
    uint64_t rejected_requests = 0;
    uint64_t replication_retries = 0;
    uint64_t read_repairs = 0;
    uint64_t hints_replayed = 0;

    double cache_hit_ratio() const noexcept {
        uint64_t total = cache_hits + cache_misses;
        return total == 0 ? 0.0 : static_cast<double>(cache_hits) / static_cast<double>(total);
    }

    std::string format() const;
};

class MetricsCollector {
public:
    void inc_puts() noexcept { puts_.fetch_add(1, std::memory_order_relaxed); }
    void inc_gets() noexcept { gets_.fetch_add(1, std::memory_order_relaxed); }
    void inc_updates() noexcept { updates_.fetch_add(1, std::memory_order_relaxed); }
    void inc_deletes() noexcept { deletes_.fetch_add(1, std::memory_order_relaxed); }
    void inc_exists() noexcept { exists_.fetch_add(1, std::memory_order_relaxed); }
    void inc_scans() noexcept { scans_.fetch_add(1, std::memory_order_relaxed); }
    void inc_queries() noexcept { queries_.fetch_add(1, std::memory_order_relaxed); }
    void inc_wal_writes() noexcept { wal_writes_.fetch_add(1, std::memory_order_relaxed); }
    void inc_wal_syncs() noexcept { wal_syncs_.fetch_add(1, std::memory_order_relaxed); }
    void inc_memtable_flushes() noexcept { memtable_flushes_.fetch_add(1, std::memory_order_relaxed); }
    void inc_compactions() noexcept { compactions_.fetch_add(1, std::memory_order_relaxed); }
    void inc_bloom_rejections() noexcept { bloom_rejections_.fetch_add(1, std::memory_order_relaxed); }
    void inc_cache_hits() noexcept { cache_hits_.fetch_add(1, std::memory_order_relaxed); }
    void inc_cache_misses() noexcept { cache_misses_.fetch_add(1, std::memory_order_relaxed); }
    void inc_active_connections() noexcept { active_connections_.fetch_add(1, std::memory_order_relaxed); }
    void dec_active_connections() noexcept { active_connections_.fetch_sub(1, std::memory_order_relaxed); }
    void inc_rejected_requests() noexcept { rejected_requests_.fetch_add(1, std::memory_order_relaxed); }
    void inc_replication_retries() noexcept { replication_retries_.fetch_add(1, std::memory_order_relaxed); }
    void inc_read_repairs() noexcept { read_repairs_.fetch_add(1, std::memory_order_relaxed); }
    void inc_hints_replayed(uint64_t n = 1) noexcept { hints_replayed_.fetch_add(n, std::memory_order_relaxed); }

    MetricsSnapshot snapshot() const noexcept;

private:
    std::atomic<uint64_t> puts_{0};
    std::atomic<uint64_t> gets_{0};
    std::atomic<uint64_t> updates_{0};
    std::atomic<uint64_t> deletes_{0};
    std::atomic<uint64_t> exists_{0};
    std::atomic<uint64_t> scans_{0};
    std::atomic<uint64_t> queries_{0};
    std::atomic<uint64_t> wal_writes_{0};
    std::atomic<uint64_t> wal_syncs_{0};
    std::atomic<uint64_t> memtable_flushes_{0};
    std::atomic<uint64_t> compactions_{0};
    std::atomic<uint64_t> bloom_rejections_{0};
    std::atomic<uint64_t> cache_hits_{0};
    std::atomic<uint64_t> cache_misses_{0};
    std::atomic<uint64_t> active_connections_{0};
    std::atomic<uint64_t> rejected_requests_{0};
    std::atomic<uint64_t> replication_retries_{0};
    std::atomic<uint64_t> read_repairs_{0};
    std::atomic<uint64_t> hints_replayed_{0};
};

}  // namespace atlas
