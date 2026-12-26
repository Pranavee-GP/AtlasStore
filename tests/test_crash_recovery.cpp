#include "test_framework.hpp"

#include "atlas/storage/storage_engine.hpp"

#include <filesystem>
#include <fstream>
#include <string>
#include <sys/wait.h>
#include <unistd.h>

using namespace atlas;
namespace fs = std::filesystem;

namespace {

std::string make_temp_dir(const std::string& suffix) {
    std::string dir = "/tmp/atlas_crash_" + suffix;
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    return dir;
}

}  // namespace

ATLAS_TEST(WalCorruptTailTruncationAndRecovery) {
    StorageConfig cfg;
    cfg.data_dir = make_temp_dir("corrupt_tail");
    cfg.wal_sync_policy = SyncPolicy::ALWAYS;
    cfg.memtable_max_bytes = 1024 * 1024;  // keep records in WAL + MemTable

    {
        StorageEngine engine(cfg);
        ASSERT_TRUE(engine.open().ok());
        for (int i = 0; i < 50; ++i) {
            ASSERT_TRUE(engine.put("k" + std::to_string(i), "v" + std::to_string(i)).ok());
        }
        ASSERT_TRUE(engine.del("k10").ok());
        engine.close();
    }

    // Append garbage partial record bytes simulating mid-write power loss
    {
        std::ofstream ofs(cfg.data_dir + "/atlas.wal", std::ios::binary | std::ios::app);
        const char junk[] = "ATWL\xDE\xAD\xBE\xEF\x01\x02partial_corrupt_tail";
        ofs.write(junk, sizeof(junk) - 1);
    }

    StorageEngine recovered(cfg);
    ASSERT_TRUE(recovered.open().ok());
    auto st = recovered.stats();
    ASSERT_TRUE(st.last_recovery.had_corrupt_tail);
    ASSERT_TRUE(st.last_recovery.truncated_bytes > 0);
    ASSERT_EQ(st.last_recovery.valid_records, 51U);

    for (int i = 0; i < 50; ++i) {
        auto res = recovered.get("k" + std::to_string(i));
        if (i == 10) {
            ASSERT_EQ(res.status().code(), StatusCode::NOT_FOUND);
        } else {
            ASSERT_TRUE(res.ok());
            ASSERT_EQ(res.value(), "v" + std::to_string(i));
        }
    }

    // Subsequent writes after recovery must succeed cleanly
    ASSERT_TRUE(recovered.put("post_recovery", "ok").ok());
    recovered.close();

    StorageEngine reopened(cfg);
    ASSERT_TRUE(reopened.open().ok());
    ASSERT_FALSE(reopened.stats().last_recovery.had_corrupt_tail);
    ASSERT_EQ(reopened.get("post_recovery").value(), "ok");
}

ATLAS_TEST(ProcessCrashSimulationViaForkAndHardExit) {
    StorageConfig cfg;
    cfg.data_dir = make_temp_dir("fork_crash");
    cfg.wal_sync_policy = SyncPolicy::ALWAYS;
    cfg.memtable_max_bytes = 4096;

    pid_t pid = ::fork();
    ASSERT_TRUE(pid >= 0);

    if (pid == 0) {
        // Child process: write records (some flushed to SSTable, some only in WAL) and crash abruptly
        StorageEngine child_engine(cfg);
        if (!child_engine.open().ok()) {
            ::_exit(2);
        }
        for (int i = 0; i < 120; ++i) {
            if (!child_engine.put("crash_key_" + std::to_string(i), "val_" + std::to_string(i)).ok()) {
                ::_exit(3);
            }
        }
        if (!child_engine.del("crash_key_5").ok()) {
            ::_exit(4);
        }
        if (!child_engine.put("crash_key_100", "updated_before_crash").ok()) {
            ::_exit(5);
        }
        // Hard crash without destructors or clean close()!
        ::_exit(99);
    }

    int status = 0;
    ASSERT_TRUE(::waitpid(pid, &status, 0) == pid);
    ASSERT_TRUE(WIFEXITED(status));
    ASSERT_EQ(WEXITSTATUS(status), 99);

    // Parent restarts engine from crashed directory and verifies all durable state
    StorageEngine recovered(cfg);
    ASSERT_TRUE(recovered.open().ok());

    for (int i = 0; i < 120; ++i) {
        auto res = recovered.get("crash_key_" + std::to_string(i));
        if (i == 5) {
            ASSERT_EQ(res.status().code(), StatusCode::NOT_FOUND);
        } else if (i == 100) {
            ASSERT_TRUE(res.ok());
            ASSERT_EQ(res.value(), "updated_before_crash");
        } else {
            ASSERT_TRUE(res.ok());
            ASSERT_EQ(res.value(), "val_" + std::to_string(i));
        }
    }
}

ATLAS_TEST_MAIN()
