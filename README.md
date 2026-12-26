# AtlasStore — Distributed Storage & Query Engine

AtlasStore is a lightweight, persistent, multi-threaded, distributed key-value storage and query engine written from scratch in **C++20** with zero third-party library dependencies.

It demonstrates end-to-end systems engineering across **Object-Oriented Design**, **Data Structures & Algorithms**, **Database Internals (LSM-Tree)**, **Operating Systems & Concurrency**, **POSIX TCP Networking**, and **Distributed Systems (Consistent Hashing & Quorum Replication)**.

> **Disclaimer:** AtlasStore is an independent educational systems engineering project inspired by publicly documented distributed storage concepts (such as Amazon Dynamo and LSM-tree storage engines). It is **not** an Amazon product or a production replacement for DynamoDB.

---

## Core Capabilities (All Verified by Automated Tests)

- **Custom Data Structures (from scratch, C++20):**
  - Open-addressing Robin Hood `HashMap` with backward-shift deletion (no tombstones)
  - Balanced `BPlusTree` with full split/borrow/merge rebalancing and doubly-linked leaves
  - $O(1)$ average `LruCache` with hit/miss/eviction metrics
  - Double-hashed `BloomFilter` with binary serialization (~1.00% measured FPR)
  - Contiguous binary `MinHeap` for $k$-way SSTable merge compaction
  - 64-bit `ConsistentHashRing` with virtual nodes and distinct-physical-node preference lists
- **LSM-Tree Storage Engine (`StorageEngine`):**
  - CRC-32 checksummed **Write-Ahead Log (`WALManager`)** with configurable `SyncPolicy` (`ALWAYS`, `BATCH`, `NONE`) and automatic corrupt-tail truncation on crash recovery
  - Dual-indexed thread-safe **MemTable** (`HashMap` + `BPlusTree`) with tombstone markers
  - Immutable binary **SSTables** with sparse block index, serialized Bloom filter, CRC-protected footer, and atomic `.tmp` + `fsync` + `rename` publishing
  - **$k$-way merge Compaction (`CompactionManager`)** using `MinHeap`, resolving overwrites and reclaiming tombstones without polluting the buffer pool
  - Thread-safe **LRU Buffer Pool (`BufferPool`)** caching SSTable blocks
  - **Secondary Attribute Index (`IndexManager`)** supporting `field=val;field2=val2` and flat JSON payloads (`QUERY INDEX` / `QUERY field=val`) plus ordered `SCAN` and `QUERY RANGE`
- **Concurrency & Networking:**
  - Fixed-size **ThreadPool** with **bounded FIFO queue** backpressure and clean drain shutdown
  - POSIX **TCP Server & Client** with length-prefixed binary-safe framing, `poll()` timeouts, `MSG_NOSIGNAL`, connection limits (`ConnectionManager`), and abrupt-disconnect resilience
- **Distributed Cluster Layer:**
  - 3-node local or containerized cluster (`atlas_node` + `atlas_router` + `atlas_cli`)
  - Dynamo-style configurable quorum replication (**$N=3, W=2, R=2$**) with timeouts and retries
  - Last-Write-Wins (LWW) conflict resolution, **Read Repair**, **Hinted Handoff**, periodic `HEALTH` checks, and **Anti-Entropy Replica Synchronization**

---

## Repository Structure

```text
AtlasStore/
├── CMakeLists.txt              # CMake C++20 build + CTest + ASan/TSan options
├── Makefile                    # Zero-dependency GNU Make build (GCC 13 / WSL2 ready)
├── Dockerfile                  # Multi-stage Ubuntu 24.04 container build
├── docker-compose.yml          # 3 storage nodes + 1 cluster router
├── .github/workflows/ci.yml    # GitHub Actions (Release, ASan+UBSan, TSan)
├── include/atlas/
│   ├── common/                 # Status, Result<T>, Config, CRC32, MetricsCollector
│   ├── ds/                     # HashMap, BPlusTree, LruCache, BloomFilter, MinHeap, ConsistentHashRing
│   ├── storage/                # WALManager, MemTable, SSTable, Compaction, BufferPool, IndexManager, StorageEngine
│   ├── concurrency/            # Bounded ThreadPool
│   ├── database/               # Database facade
│   ├── network/                # Protocol, ConnectionManager, RequestHandler, RequestRouter, TcpServer, TcpClient
│   └── distributed/            # Node, NodeManager, RecoveryManager, ReplicationManager, ClusterRouter
├── src/
│   ├── common/ storage/ concurrency/ database/ network/ distributed/
│   └── apps/                   # atlas_node, atlas_router, atlas_cli, atlas_bench
├── tests/                      # 6 automated unit, crash-recovery, concurrency, network & cluster suites
└── docs/                       # Detailed engineering documentation & 10 Mermaid architecture diagrams
```

---

## Quick Start (Linux / Ubuntu 24.04 / WSL2)

### Build & Run Tests with GNU Make
```bash
make -j all
make test
make bench
```

### Build & Run Tests with CMake
```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
ctest --test-dir build --output-on-failure
```

### Run Sanitizers (ASan/UBSan & ThreadSanitizer)
```bash
make -j test-asan
make -j test-tsan
```

### Launch a 3-Node Local Cluster & CLI
```bash
./build/atlas_node --id node1 --port 7001 --data ./data/node1 &
./build/atlas_node --id node2 --port 7002 --data ./data/node2 &
./build/atlas_node --id node3 --port 7003 --data ./data/node3 &
./build/atlas_router --port 7000 --nodes node1=127.0.0.1:7001,node2=127.0.0.1:7002,node3=127.0.0.1:7003 --rf 3 --w 2 --r 2 &

./build/atlas_cli --port 7000
```

### Launch with Docker Compose
```bash
docker compose up --build
```

---

## Measured Benchmarks (Reproducible via `make bench`)

Measured on Ubuntu 24.04.5 LTS (WSL2, Linux 6.18, 8 vCPUs), GCC 13.3.0 `-O2`:

| Benchmark | Measured Throughput | p50 Latency | p95 / Notes |
| --- | --- | --- | --- |
| `HashMap<string,int>` `get` (50k) | 22,951,920 ops/s | 0.04 µs/op | Open addressing + Robin Hood |
| `BPlusTree<string,int,32>` `get` (50k) | 10,041,895 ops/s | 0.10 µs/op | 1,000-key range scan in 56.66 µs |
| `LruCache<int,int>(4096)` (50k) | 28,239,892 ops/s | 0.04 µs/op | 76.89% hit ratio |
| `BloomFilter` probe (50k absent) | 14,282,368 ops/s | 0.07 µs/op | **1.00%** empirical FPR (59.9 KiB) |
| `ConsistentHashRing` (64 vnodes) | 15,064,661 lookups/s | 0.07 µs/op | Shares: 33.79% / 30.67% / 35.55% |
| Storage `PUT` (`SyncPolicy::BATCH`, 10k) | 12,538.33 ops/s | 2.89 µs | p95 = 19.06 µs, p99 = 4,045 µs |
| Storage `PUT` (`SyncPolicy::ALWAYS`, 200) | 246.45 ops/s | 3,642.55 µs | Every op `fsync()`ed to storage |
| Storage `GET` (10k random SSTable) | 484,511.45 ops/s | 1.27 µs | p95 = 3.37 µs, **78.79%** BufferPool hit ratio |
| 3-Node Quorum `PUT` (`N=3, W=2`, loopback) | 1,213.79 ops/s | 489.64 µs | p95 = 1,175.83 µs |
| 3-Node Quorum `GET` (`N=3, R=2`, loopback) | 2,082.15 ops/s | 415.83 µs | p95 = 828.10 µs |

---

## Documentation Index

- [Environment Inspection Report](docs/ENVIRONMENT.md)
- [Architecture Diagrams (10 Mermaid Diagrams)](docs/architecture/README.md)
- [Object-Oriented Design & C++20 Ownership](docs/OOP_DESIGN.md)
- [Data Structures & Complexity Analysis](docs/DATA_STRUCTURES.md)
- [Database Internals (LSM, WAL, SSTable, Compaction, BufferPool)](docs/DATABASE_INTERNALS.md)
- [Operating Systems & Concurrency](docs/CONCURRENCY.md)
- [Distributed Systems & Consistency Semantics](docs/DISTRIBUTED_SYSTEMS.md)
- [Wire Protocol & CLI Reference](docs/API_PROTOCOL.md)
- [Video Walkthrough Script (Problem → Solution) & Modulated Voiceover](docs/VIDEO_SCRIPT.md) ([1080p MP4 Video](docs/media/atlasstore_walkthrough.mp4) | [MP3 Audio](docs/media/atlasstore_voiceover.mp3))
