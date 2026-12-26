#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <string>
#include <vector>

namespace atlas {

using Key = std::string;
using Value = std::string;
using Timestamp = uint64_t;
using Lsn = uint64_t;

enum class SyncPolicy : uint8_t {
    ALWAYS = 0,  // fsync after every WAL append
    BATCH = 1,   // write to OS page cache immediately; periodic or threshold fsync
    NONE = 2     // rely on OS page cache flush
};

struct Record {
    Key key;
    Value value;
    Timestamp timestamp = 0;
    bool tombstone = false;
};

struct KeyValue {
    Key key;
    Value value;
    Timestamp timestamp = 0;
};

inline Timestamp now_micros() {
    using namespace std::chrono;
    static std::atomic<uint64_t> last_ts{0};
    uint64_t wall = static_cast<uint64_t>(
        duration_cast<microseconds>(system_clock::now().time_since_epoch()).count());
    uint64_t prev = last_ts.load(std::memory_order_relaxed);
    while (true) {
        uint64_t next = (wall > prev) ? wall : (prev + 1);
        if (last_ts.compare_exchange_weak(prev, next, std::memory_order_relaxed)) {
            return next;
        }
    }
}

}  // namespace atlas
