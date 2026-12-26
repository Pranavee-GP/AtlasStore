#include "atlas/database/database.hpp"
#include "atlas/distributed/cluster_router.hpp"
#include "atlas/distributed/node.hpp"
#include "atlas/ds/bloom_filter.hpp"
#include "atlas/ds/bplus_tree.hpp"
#include "atlas/ds/consistent_hash.hpp"
#include "atlas/ds/hash_map.hpp"
#include "atlas/ds/lru_cache.hpp"
#include "atlas/ds/min_heap.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <memory>
#include <numeric>
#include <random>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

using namespace atlas;
namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

namespace {

struct LatencySummary {
    double ops_per_sec = 0.0;
    double mean_us = 0.0;
    double p50_us = 0.0;
    double p95_us = 0.0;
    double p99_us = 0.0;
};

LatencySummary summarize(std::vector<double>& lat_us, double elapsed_sec) {
    LatencySummary s;
    if (lat_us.empty() || elapsed_sec <= 0.0) {
        return s;
    }
    std::sort(lat_us.begin(), lat_us.end());
    s.ops_per_sec = static_cast<double>(lat_us.size()) / elapsed_sec;
    s.mean_us = std::accumulate(lat_us.begin(), lat_us.end(), 0.0) / static_cast<double>(lat_us.size());
    auto pct = [&](double p) {
        size_t idx = std::min(lat_us.size() - 1, static_cast<size_t>(p * static_cast<double>(lat_us.size())));
        return lat_us[idx];
    };
    s.p50_us = pct(0.50);
    s.p95_us = pct(0.95);
    s.p99_us = pct(0.99);
    return s;
}

std::string fresh_dir(const std::string& name) {
    std::string d = "/tmp/atlas_bench_" + name;
    std::error_code ec;
    fs::remove_all(d, ec);
    fs::create_directories(d, ec);
    return d;
}

}  // namespace

int main() {
    std::cout << std::fixed << std::setprecision(2);
    std::cout << "======================================================================\n";
    std::cout << "AtlasStore Reproducible Benchmark Suite\n";
    std::cout << "======================================================================\n\n";

    // 1. Data Structure Microbenchmarks
    std::cout << "[1] Data Structure Microbenchmarks (N = 50,000)\n";
    constexpr int N = 50000;
    std::vector<std::string> keys;
    keys.reserve(N);
    for (int i = 0; i < N; ++i) {
        keys.push_back("key_" + std::to_string(100000 + i));
    }

    // HashMap
    {
        HashMap<std::string, int> hm(16);
        auto t0 = Clock::now();
        for (int i = 0; i < N; ++i) {
            hm.put(keys[i], i);
        }
        double put_ms = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
        auto t1 = Clock::now();
        long long sum = 0;
        for (int i = 0; i < N; ++i) {
            if (auto* v = hm.get(keys[i])) {
                sum += *v;
            }
        }
        double get_ms = std::chrono::duration<double, std::milli>(Clock::now() - t1).count();
        std::cout << "  HashMap<string,int>       : put=" << (N / (put_ms / 1000.0))
                  << " ops/s (" << (put_ms * 1000.0 / N) << " us/op)"
                  << " | get=" << (N / (get_ms / 1000.0))
                  << " ops/s (" << (get_ms * 1000.0 / N) << " us/op) [chk=" << (sum > 0) << "]\n";
    }

    // BPlusTree
    {
        BPlusTree<std::string, int, 32> tree;
        auto t0 = Clock::now();
        for (int i = 0; i < N; ++i) {
            tree.put(keys[i], i);
        }
        double put_ms = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
        auto t1 = Clock::now();
        long long sum = 0;
        for (int i = 0; i < N; ++i) {
            if (auto* v = tree.get(keys[i])) {
                sum += *v;
            }
        }
        double get_ms = std::chrono::duration<double, std::milli>(Clock::now() - t1).count();
        auto t2 = Clock::now();
        auto range = tree.range_query("key_110000", "key_110999");
        double scan_us = std::chrono::duration<double, std::micro>(Clock::now() - t2).count();
        std::cout << "  BPlusTree<string,int,32>  : put=" << (N / (put_ms / 1000.0))
                  << " ops/s | get=" << (N / (get_ms / 1000.0))
                  << " ops/s | 1000-key range=" << scan_us << " us (n=" << range.size()
                  << ", h=" << tree.height() << ", chk=" << (sum > 0) << ")\n";
    }

    // LRU Cache
    {
        LruCache<int, int> cache(4096);
        std::mt19937 rng(42);
        std::uniform_int_distribution<int> hot_dist(0, 5000);
        auto t0 = Clock::now();
        for (int i = 0; i < N; ++i) {
            int k = hot_dist(rng);
            if (!cache.get(k).has_value()) {
                cache.put(k, i);
            }
        }
        double ms = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
        std::cout << "  LruCache<int,int>(4096)   : " << (N / (ms / 1000.0))
                  << " ops/s (" << (ms * 1000.0 / N) << " us/op) | hit_ratio="
                  << (cache.hit_ratio() * 100.0) << "%\n";
    }

    // Bloom Filter
    {
        BloomFilter bf(N, 0.01);
        auto t0 = Clock::now();
        for (int i = 0; i < N; ++i) {
            bf.add(keys[i]);
        }
        double add_ms = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
        size_t fp = 0;
        auto t1 = Clock::now();
        for (int i = 0; i < N; ++i) {
            if (bf.might_contain("absent_" + std::to_string(i))) {
                ++fp;
            }
        }
        double probe_ms = std::chrono::duration<double, std::milli>(Clock::now() - t1).count();
        std::cout << "  BloomFilter(p=0.01)       : add=" << (N / (add_ms / 1000.0))
                  << " ops/s | probe=" << (N / (probe_ms / 1000.0))
                  << " ops/s | empirical_fpr=" << (100.0 * fp / N)
                  << "% | bytes=" << bf.byte_size() << "\n";
    }

    // MinHeap
    {
        MinHeap<int> heap;
        heap.reserve(N);
        std::mt19937 rng(7);
        auto t0 = Clock::now();
        for (int i = 0; i < N; ++i) {
            heap.push(static_cast<int>(rng()));
        }
        int last = -1;
        while (!heap.empty()) {
            last = heap.pop();
        }
        double ms = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
        std::cout << "  MinHeap<int> (push+pop)   : " << (N / (ms / 1000.0))
                  << " pairs/s (" << (ms * 1000.0 / N) << " us/pair) [chk=" << (last != 0) << "]\n";
    }

    // ConsistentHashRing
    {
        ConsistentHashRing ring(64);
        ring.add_node("node1");
        ring.add_node("node2");
        ring.add_node("node3");
        std::unordered_map<std::string, size_t> dist;
        auto t0 = Clock::now();
        for (int i = 0; i < N; ++i) {
            dist[*ring.get_node(keys[i])]++;
        }
        double ms = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
        std::cout << "  ConsistentHashRing(64vn)  : " << (N / (ms / 1000.0))
                  << " lookups/s | shares=("
                  << (100.0 * dist["node1"] / N) << "%, "
                  << (100.0 * dist["node2"] / N) << "%, "
                  << (100.0 * dist["node3"] / N) << "%)\n\n";
    }

    // 2. Single-Node Storage Engine Benchmarks
    std::cout << "[2] Storage Engine Benchmarks (WAL + MemTable + SSTable + BufferPool)\n";
    {
        StorageConfig cfg;
        cfg.data_dir = fresh_dir("engine_batch");
        cfg.memtable_max_bytes = 256 * 1024;
        cfg.compaction_trigger_tables = 4;
        cfg.buffer_pool_capacity = 512;
        cfg.wal_sync_policy = SyncPolicy::BATCH;
        cfg.wal_batch_sync_ops = 64;

        Database db(cfg);
        db.open();

        constexpr int kWrites = 10000;
        std::vector<double> put_lats;
        put_lats.reserve(kWrites);
        auto t0 = Clock::now();
        for (int i = 0; i < kWrites; ++i) {
            std::string k = "rec:" + std::string(6 - std::to_string(i).size(), '0') + std::to_string(i);
            std::string v = "team=t" + std::to_string(i % 20) + ";payload=atlas_bench_record_value";
            auto op0 = Clock::now();
            db.put(k, v);
            put_lats.push_back(std::chrono::duration<double, std::micro>(Clock::now() - op0).count());
        }
        double put_sec = std::chrono::duration<double>(Clock::now() - t0).count();
        auto put_sum = summarize(put_lats, put_sec);
        std::cout << "  PUT (BATCH fsync/64, 10k) : " << put_sum.ops_per_sec
                  << " ops/s | p50=" << put_sum.p50_us << " us | p95=" << put_sum.p95_us
                  << " us | p99=" << put_sum.p99_us << " us\n";

        db.flush();

        // Warm GET benchmark
        std::vector<double> get_lats;
        get_lats.reserve(kWrites);
        std::mt19937 rng(99);
        std::uniform_int_distribution<int> id_dist(0, kWrites - 1);
        auto g0 = Clock::now();
        for (int i = 0; i < kWrites; ++i) {
            int id = id_dist(rng);
            std::string k = "rec:" + std::string(6 - std::to_string(id).size(), '0') + std::to_string(id);
            auto op0 = Clock::now();
            auto res = db.get(k);
            (void)res;
            get_lats.push_back(std::chrono::duration<double, std::micro>(Clock::now() - op0).count());
        }
        double get_sec = std::chrono::duration<double>(Clock::now() - g0).count();
        auto get_sum = summarize(get_lats, get_sec);
        auto st = db.stats();
        std::cout << "  GET (10k random SSTable)  : " << get_sum.ops_per_sec
                  << " ops/s | p50=" << get_sum.p50_us << " us | p95=" << get_sum.p95_us
                  << " us | p99=" << get_sum.p99_us << " us | cache_hit="
                  << (st.buffer_pool.hit_ratio * 100.0) << "%\n";

        // Secondary index query benchmark
        auto q0 = Clock::now();
        auto qres = db.query_index("team", "t5");
        double q_us = std::chrono::duration<double, std::micro>(Clock::now() - q0).count();
        std::cout << "  QUERY_INDEX (team=t5)     : " << q_us << " us (" << qres.value().size()
                  << " rows)\n";
        db.close();
    }

    // Durable ALWAYS fsync benchmark (smaller N because each fsync hits disk)
    {
        StorageConfig cfg;
        cfg.data_dir = fresh_dir("engine_always");
        cfg.wal_sync_policy = SyncPolicy::ALWAYS;
        Database db(cfg);
        db.open();
        constexpr int kDurableWrites = 200;
        std::vector<double> lats;
        lats.reserve(kDurableWrites);
        auto t0 = Clock::now();
        for (int i = 0; i < kDurableWrites; ++i) {
            auto op0 = Clock::now();
            db.put("dur:" + std::to_string(i), "durable_value");
            lats.push_back(std::chrono::duration<double, std::micro>(Clock::now() - op0).count());
        }
        double sec = std::chrono::duration<double>(Clock::now() - t0).count();
        auto s = summarize(lats, sec);
        std::cout << "  PUT (ALWAYS fsync, 200)   : " << s.ops_per_sec
                  << " ops/s | p50=" << s.p50_us << " us | p99=" << s.p99_us << " us\n\n";
        db.close();
    }

    // 3. Concurrency Scaling Benchmark (80% GET / 20% PUT)
    std::cout << "[3] Multi-Threaded Scaling (80% GET / 20% PUT, 4,000 ops/thread)\n";
    for (int nthreads : {1, 2, 4, 8}) {
        StorageConfig cfg;
        cfg.data_dir = fresh_dir("scale_" + std::to_string(nthreads));
        cfg.wal_sync_policy = SyncPolicy::NONE;
        cfg.memtable_max_bytes = 512 * 1024;
        Database db(cfg);
        db.open();
        for (int i = 0; i < 2000; ++i) {
            db.put("k:" + std::to_string(i), "initial_val_" + std::to_string(i));
        }

        constexpr int kOpsPerThread = 4000;
        auto t0 = Clock::now();
        std::vector<std::thread> workers;
        for (int t = 0; t < nthreads; ++t) {
            workers.emplace_back([&, t]() {
                std::mt19937 rng(static_cast<uint32_t>(100 + t));
                std::uniform_int_distribution<int> kdist(0, 1999);
                for (int i = 0; i < kOpsPerThread; ++i) {
                    int id = kdist(rng);
                    if (i % 5 == 0) {
                        db.put("k:" + std::to_string(id), "v_t" + std::to_string(t));
                    } else {
                        (void)db.get("k:" + std::to_string(id));
                    }
                }
            });
        }
        for (auto& w : workers) {
            w.join();
        }
        double sec = std::chrono::duration<double>(Clock::now() - t0).count();
        double total_ops = static_cast<double>(nthreads * kOpsPerThread);
        std::cout << "  threads=" << nthreads << " : " << (total_ops / sec)
                  << " total ops/s (" << (sec * 1000.0) << " ms)\n";
        db.close();
    }
    std::cout << "\n";

    // 4. 3-Node Local Cluster Quorum Benchmark (N=3, W=2, R=2 over loopback TCP)
    std::cout << "[4] 3-Node Local Cluster Benchmark (N=3, W=2, R=2, loopback TCP)\n";
    {
        std::string base = fresh_dir("cluster");
        std::vector<std::unique_ptr<Node>> nodes;
        ClusterConfig ccfg;
        ccfg.replication_factor = 3;
        ccfg.write_quorum = 2;
        ccfg.read_quorum = 2;
        ccfg.health_check_interval_ms = 5000;

        for (int i = 1; i <= 3; ++i) {
            NodeConfig nc;
            nc.node_id = "node" + std::to_string(i);
            nc.server.host = "127.0.0.1";
            nc.server.port = 0;
            nc.server.worker_threads = 4;
            nc.storage.data_dir = base + "/" + nc.node_id;
            nc.storage.wal_sync_policy = SyncPolicy::BATCH;
            auto node = std::make_unique<Node>(nc);
            node->start();
            ccfg.nodes.push_back({nc.node_id, "127.0.0.1", node->port()});
            nodes.push_back(std::move(node));
        }

        ClusterRouter router(ccfg);
        router.start();

        constexpr int kClusterOps = 300;
        std::vector<double> put_lats;
        put_lats.reserve(kClusterOps);
        auto t0 = Clock::now();
        for (int i = 0; i < kClusterOps; ++i) {
            auto op0 = Clock::now();
            router.put("ck:" + std::to_string(i), "cv_" + std::to_string(i));
            put_lats.push_back(std::chrono::duration<double, std::micro>(Clock::now() - op0).count());
        }
        double put_sec = std::chrono::duration<double>(Clock::now() - t0).count();
        auto psum = summarize(put_lats, put_sec);
        std::cout << "  Quorum PUT (N=3,W=2, 300) : " << psum.ops_per_sec
                  << " ops/s | p50=" << psum.p50_us << " us | p95=" << psum.p95_us
                  << " us | p99=" << psum.p99_us << " us\n";

        std::vector<double> get_lats;
        get_lats.reserve(kClusterOps);
        auto g0 = Clock::now();
        for (int i = 0; i < kClusterOps; ++i) {
            auto op0 = Clock::now();
            (void)router.get("ck:" + std::to_string(i));
            get_lats.push_back(std::chrono::duration<double, std::micro>(Clock::now() - op0).count());
        }
        double get_sec = std::chrono::duration<double>(Clock::now() - g0).count();
        auto gsum = summarize(get_lats, get_sec);
        std::cout << "  Quorum GET (N=3,R=2, 300) : " << gsum.ops_per_sec
                  << " ops/s | p50=" << gsum.p50_us << " us | p95=" << gsum.p95_us
                  << " us | p99=" << gsum.p99_us << " us\n";

        router.stop();
        for (auto& n : nodes) {
            n->stop();
        }
    }

    std::cout << "\n======================================================================\n";
    return 0;
}
