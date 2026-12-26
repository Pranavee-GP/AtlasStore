#include "atlas/common/metrics.hpp"

#include <iomanip>
#include <sstream>

namespace atlas {

std::string MetricsSnapshot::format() const {
    std::ostringstream oss;
    oss << "puts=" << puts
        << " gets=" << gets
        << " updates=" << updates
        << " deletes=" << deletes
        << " exists=" << exists
        << " scans=" << scans
        << " queries=" << queries
        << " wal_writes=" << wal_writes
        << " wal_syncs=" << wal_syncs
        << " memtable_flushes=" << memtable_flushes
        << " compactions=" << compactions
        << " bloom_rejections=" << bloom_rejections
        << " cache_hits=" << cache_hits
        << " cache_misses=" << cache_misses
        << " cache_hit_ratio=" << std::fixed << std::setprecision(4) << cache_hit_ratio()
        << " active_connections=" << active_connections
        << " rejected_requests=" << rejected_requests
        << " replication_retries=" << replication_retries
        << " read_repairs=" << read_repairs
        << " hints_replayed=" << hints_replayed;
    return oss.str();
}

MetricsSnapshot MetricsCollector::snapshot() const noexcept {
    MetricsSnapshot s;
    s.puts = puts_.load(std::memory_order_relaxed);
    s.gets = gets_.load(std::memory_order_relaxed);
    s.updates = updates_.load(std::memory_order_relaxed);
    s.deletes = deletes_.load(std::memory_order_relaxed);
    s.exists = exists_.load(std::memory_order_relaxed);
    s.scans = scans_.load(std::memory_order_relaxed);
    s.queries = queries_.load(std::memory_order_relaxed);
    s.wal_writes = wal_writes_.load(std::memory_order_relaxed);
    s.wal_syncs = wal_syncs_.load(std::memory_order_relaxed);
    s.memtable_flushes = memtable_flushes_.load(std::memory_order_relaxed);
    s.compactions = compactions_.load(std::memory_order_relaxed);
    s.bloom_rejections = bloom_rejections_.load(std::memory_order_relaxed);
    s.cache_hits = cache_hits_.load(std::memory_order_relaxed);
    s.cache_misses = cache_misses_.load(std::memory_order_relaxed);
    s.active_connections = active_connections_.load(std::memory_order_relaxed);
    s.rejected_requests = rejected_requests_.load(std::memory_order_relaxed);
    s.replication_retries = replication_retries_.load(std::memory_order_relaxed);
    s.read_repairs = read_repairs_.load(std::memory_order_relaxed);
    s.hints_replayed = hints_replayed_.load(std::memory_order_relaxed);
    return s;
}

}  // namespace atlas
