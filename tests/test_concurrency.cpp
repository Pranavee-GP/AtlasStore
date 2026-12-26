#include "test_framework.hpp"

#include "atlas/concurrency/thread_pool.hpp"
#include "atlas/database/database.hpp"

#include <atomic>
#include <chrono>
#include <filesystem>
#include <future>
#include <string>
#include <thread>
#include <vector>

using namespace atlas;
namespace fs = std::filesystem;

namespace {

std::string make_temp_dir(const std::string& suffix) {
    std::string dir = "/tmp/atlas_conc_" + suffix;
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    return dir;
}

}  // namespace

ATLAS_TEST(ThreadPoolBoundedQueueAndDrainShutdown) {
    ThreadPool pool(2, 4);
    std::atomic<int> completed{0};
    std::mutex gate_mu;
    std::condition_variable gate_cv;
    bool release = false;

    // Occupy both worker threads
    for (int i = 0; i < 2; ++i) {
        ASSERT_TRUE(pool.submit([&]() {
            std::unique_lock<std::mutex> lk(gate_mu);
            gate_cv.wait(lk, [&]() { return release; });
            completed.fetch_add(1, std::memory_order_relaxed);
        }));
    }

    // Give workers time to pick up the 2 blocking tasks
    std::this_thread::sleep_for(std::chrono::milliseconds(30));

    // Fill the bounded queue (capacity 4)
    int accepted = 0;
    int rejected = 0;
    for (int i = 0; i < 8; ++i) {
        if (pool.try_submit([&]() { completed.fetch_add(1, std::memory_order_relaxed); })) {
            ++accepted;
        } else {
            ++rejected;
        }
    }
    ASSERT_TRUE(accepted >= 4);
    ASSERT_TRUE(rejected >= 1);

    {
        std::lock_guard<std::mutex> lk(gate_mu);
        release = true;
    }
    gate_cv.notify_all();

    pool.shutdown(true);
    ASSERT_EQ(completed.load(), 2 + accepted);
    ASSERT_FALSE(pool.try_submit([]() {}));
}

ATLAS_TEST(DatabaseConcurrentReadsWritesFlushesAndQueries) {
    StorageConfig cfg;
    cfg.data_dir = make_temp_dir("rw_stress");
    cfg.memtable_max_bytes = 4096;
    cfg.compaction_trigger_tables = 3;
    cfg.wal_sync_policy = SyncPolicy::BATCH;

    Database db(cfg);
    ASSERT_TRUE(db.open().ok());

    constexpr int kWriters = 4;
    constexpr int kReaders = 4;
    constexpr int kOpsPerWriter = 150;
    std::atomic<bool> writers_done{false};
    std::atomic<int> read_ops{0};
    std::atomic<int> errors{0};

    std::vector<std::thread> threads;

    // Writer threads operating on disjoint key partitions + shared hot keys
    for (int w = 0; w < kWriters; ++w) {
        threads.emplace_back([&, w]() {
            for (int i = 0; i < kOpsPerWriter; ++i) {
                std::string key = "w" + std::to_string(w) + ":k" + std::to_string(i);
                std::string val = "writer=" + std::to_string(w) + ";idx=" + std::to_string(i);
                if (!db.put(key, val).ok()) {
                    errors.fetch_add(1);
                }
                if (i % 10 == 0) {
                    if (!db.update(key, val + ";upd=1").ok()) {
                        errors.fetch_add(1);
                    }
                }
                if (i % 25 == 0) {
                    if (!db.put("shared_hot", "writer=" + std::to_string(w)).ok()) {
                        errors.fetch_add(1);
                    }
                }
            }
        });
    }

    // Reader threads doing concurrent GET, EXISTS, SCAN, and secondary index QUERY
    for (int r = 0; r < kReaders; ++r) {
        threads.emplace_back([&, r]() {
            int iter = 0;
            while (!writers_done.load(std::memory_order_acquire) || iter < 50) {
                std::string key = "w" + std::to_string(iter % kWriters) + ":k" +
                                  std::to_string(iter % kOpsPerWriter);
                auto g = db.get(key);
                if (!g.ok() && g.status().code() != StatusCode::NOT_FOUND) {
                    errors.fetch_add(1);
                }
                auto ex = db.exists("shared_hot");
                if (!ex.ok()) {
                    errors.fetch_add(1);
                }
                if (iter % 15 == 0) {
                    auto sc = db.scan_prefix("w" + std::to_string(r % kWriters) + ":", 10);
                    if (!sc.ok()) {
                        errors.fetch_add(1);
                    }
                    auto q = db.query_index("writer", std::to_string(r % kWriters), 10);
                    if (!q.ok()) {
                        errors.fetch_add(1);
                    }
                }
                read_ops.fetch_add(1, std::memory_order_relaxed);
                ++iter;
            }
        });
    }

    for (int w = 0; w < kWriters; ++w) {
        threads[w].join();
    }
    writers_done.store(true, std::memory_order_release);
    for (size_t i = kWriters; i < threads.size(); ++i) {
        threads[i].join();
    }

    ASSERT_EQ(errors.load(), 0);
    ASSERT_TRUE(read_ops.load() >= kReaders * 50);

    // Verify all writer keys are intact and consistent
    for (int w = 0; w < kWriters; ++w) {
        for (int i = 0; i < kOpsPerWriter; ++i) {
            std::string key = "w" + std::to_string(w) + ":k" + std::to_string(i);
            std::string expected = "writer=" + std::to_string(w) + ";idx=" + std::to_string(i);
            if (i % 10 == 0) {
                expected += ";upd=1";
            }
            auto got = db.get(key);
            ASSERT_TRUE(got.ok());
            ASSERT_EQ(got.value(), expected);
        }
    }
}

ATLAS_TEST_MAIN()
