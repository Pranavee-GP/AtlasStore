# Operating Systems & Concurrency Engineering

AtlasStore exercises core operating systems primitives (threads, synchronization, virtual memory, POSIX file I/O, system calls, and TCP sockets) and verifies concurrency correctness with ThreadSanitizer and AddressSanitizer.

---

## 1. Concurrency Architecture

| Component | Synchronization Mechanism | Responsibility |
| --- | --- | --- |
| `ThreadPool` | `std::mutex`, two `std::condition_variable`s (`not_empty_`, `not_full_`), `std::atomic<bool> stopping_`, `std::atomic<size_t> active_tasks_` | Fixed worker pool with **bounded FIFO queue** enforcing backpressure (`try_submit` rejects immediately when full) and deterministic graceful shutdown (`shutdown(drain)`). |
| `StorageEngine` | `std::shared_mutex rw_lock_` | Reader-writer lock allowing concurrent `GET`/`EXISTS`/`SCAN`/`QUERY` (`shared_lock`) while serializing `PUT`/`UPDATE`/`DELETE`/`flush`/`compact` (`unique_lock`). |
| `MemTable` / `IndexManager` | `std::shared_mutex` | Thread-safe concurrent reads and exclusive mutations when used standalone or inside `StorageEngine`. |
| `WALManager` / `BufferPool` / `ConnectionManager` / `RecoveryManager` | `std::mutex` | Fine-grained critical sections protecting append file descriptor, LRU list/map, active socket set, and hint queues. |
| `MetricsCollector` | Lock-free `std::atomic<uint64_t>` (`memory_order_relaxed`) | Zero-lock telemetry counters avoiding contention on hot paths. |

### Safe Shutdown & Disconnect Handling
- **`ThreadPool::shutdown(drain)`**: Atomically sets `stopping_ = true`, wakes all blocked producers (`not_full_.notify_all()`) and workers (`not_empty_.notify_all()`), optionally drains queued tasks, and joins every worker thread idempotently.
- **`TcpServer::stop()`**: Sets `running_ = false`, calls `::shutdown(listen_fd_, SHUT_RDWR)` to wake `accept_loop()`, calls `ConnectionManager::shutdown_all()` to unblock any worker thread waiting in `poll()`/`recv()`, and joins the accept thread and worker pool cleanly.
- **Abrupt client disconnects**: `send()` uses `MSG_NOSIGNAL` (plus `SIGPIPE` ignored in server binaries) and `recv()`/`poll()` treat `0`-byte reads, `POLLHUP`, `ECONNRESET`, and timeouts as clean connection termination without leaking file descriptors or crashing the server.

---

## 2. Operating Systems Concepts Applied

1. **Processes vs. Threads:**
   - Each AtlasStore node (`atlas_node`) runs as an independent OS process with its own virtual address space, file descriptor table, and storage directory, providing fault isolation across nodes in a cluster.
   - Inside a node, `TcpServer` spawns an accept thread plus $K$ worker threads sharing the same address space (sharing `MemTable`, `BufferPool`, and open `SSTableReader` file descriptors without IPC serialization).
2. **Context Switching & Scheduling:**
   - Spawning one thread per connection causes excessive kernel scheduler overhead and stack memory consumption under high concurrency. A bounded `ThreadPool` caps runnable threads near CPU core count, minimizing involuntary context switches and TLB/cache thrashing.
3. **Synchronization & Avoiding Deadlocks:**
   - Consistent lock ordering prevents deadlocks: `StorageEngine::rw_lock_` is always acquired **before** `WALManager::mu_`, `MemTable::mu_`, `IndexManager::mu_`, or `BufferPool::mu_`. No inner component ever calls back into `StorageEngine`.
   - `NodeManager::mark_healthy()` copies the recovery callback and releases `NodeManager::mu_` **before** invoking `RecoveryManager::recover_node()`, preventing lock-order inversion between `NodeManager` and `RecoveryManager`.
4. **Virtual Memory & Page Cache:**
   - `WALManager` and `SSTableReader` rely on kernel page cache buffering when `SyncPolicy::BATCH` or `NONE` is configured, while `BufferPool` provides an application-level LRU cache of decoded SSTable blocks to avoid repeated user/kernel syscall transitions and `pread()` copies.
5. **File I/O & Durability System Calls:**
   - `open()`, `write()`, `pread()` (stateless positional read safe across concurrent reader threads without locking a shared file offset), `ftruncate()`, `fsync()` (flushes dirty kernel pages and inode metadata to stable storage), `rename()` (atomic POSIX directory entry replacement), and directory `fsync()`.
6. **Socket Communication System Calls:**
   - `socket(AF_INET, SOCK_STREAM, 0)`, `setsockopt(SO_REUSEADDR, TCP_NODELAY)`, `bind()`, `listen()`, `poll()` (bounded-timeout I/O readiness without busy-spinning), `accept()`, non-blocking `connect()` + `poll(POLLOUT)` + `getsockopt(SO_ERROR)` for deterministic connect timeouts, `send(..., MSG_NOSIGNAL)`, `recv()`, `shutdown()`, and `close()`.

---

## 3. Honest Scaling & Lock-Contention Analysis

Using multiple threads does **not** automatically produce linear speedup. Measured on Ubuntu 24.04 (8 vCPUs) via `./build/atlas_bench` running an in-memory-hot mixed **80% GET / 20% PUT** workload (`SyncPolicy::NONE`, 4,000 ops/thread):

| Threads | Total Ops | Elapsed Time | Aggregate Throughput | Observation |
| --- | --- | --- | --- | --- |
| 1 | 4,000 | 3.32 ms | **1,203,696 ops/s** | Zero lock contention; L1/L2 cache stays hot on one core |
| 2 | 8,000 | 25.98 ms | 307,888 ops/s | `shared_mutex` writer-exclusion + cache-line bouncing on reader count |
| 4 | 16,000 | 105.03 ms | 152,341 ops/s | 20% `unique_lock` writers block concurrent readers (Amdahl's Law) |
| 8 | 32,000 | 165.04 ms | 193,895 ops/s | Saturated on single global `rw_lock_` and WAL mutex |

### Why Throughput Drops Above 1 Thread on This Microbenchmark
When individual operations complete in `< 1 µs` (all hot in memory with `SyncPolicy::NONE`), the critical section is tiny relative to cross-core cache-coherency traffic (`MESI` invalidations on the `std::shared_mutex` atomic state word) and writer serialization on the 20% `PUT` stream. In contrast, when workloads are I/O-bound (TCP network latency, cold SSTable `pread()`, or `fsync()` group commit), multiple threads overlap blocking waits effectively.

### How to Scale Write-Heavy Workloads Further (Future Engineering Path)
1. **Hash-sharded storage partitions (striped locking):** Partition keyspace into $P$ independent `(WAL, MemTable, RWLock)` shards inside a node to reduce contention by $P\times$.
2. **Lock-free read snapshots / RCU:** Swap immutable MemTable/SSTable list pointers via atomic `std::shared_ptr` so readers never block on `shared_mutex` during flushes.
3. **Group Commit WAL:** Batch concurrent writers into a single `write()` + `fsync()` syscall instead of serializing individual disk syncs.

---

## 4. Sanitizer & Concurrency Verification

All concurrency and networking stress suites are verified under GCC 13 sanitizers:

- **ThreadSanitizer (`make test-tsan`)**:
  - `test_concurrency` (bounded queue backpressure + 8-thread simultaneous PUT/UPDATE/GET/EXISTS/SCAN/QUERY_INDEX/flush/compaction): **0 data races, 0 deadlocks**.
  - `test_networking` (multi-client concurrent TCP CRUD + abrupt disconnect recovery): **0 data races, 0 deadlocks**.
  - Executed via `setarch $(uname -m) -R` on Linux 6.18+ to work around high ASLR `mmap_rnd_bits` incompatibility with GCC 13 TSan.
- **AddressSanitizer + UndefinedBehaviorSanitizer (`make test-asan`)**:
  - All data structure, storage engine, concurrency, networking, and 3-node distributed tests: **0 memory leaks, 0 heap/stack buffer overflows, 0 undefined behavior**.
