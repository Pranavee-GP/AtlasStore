# AtlasStore Video Walkthrough — Problem, Solution & Modulated Narration Script

This document provides the complete **Problem → Solution** explanation, the gapless modulated voiceover script, and the live terminal demo commands for presenting **AtlasStore**.

- **Full 1080p Walkthrough Video (MP4):** [`docs/media/atlasstore_walkthrough.mp4`](media/atlasstore_walkthrough.mp4) (1920×1080 @ 30fps H.264/AAC, 12 synchronized technical slides + gapless modulated voiceover)
- **Standalone Voiceover Audio (MP3):** [`docs/media/atlasstore_voiceover.mp3`](media/atlasstore_voiceover.mp3) (modulated Azure Neural narration via `edge-tts`, silence-trimmed and broadcast-normalized via FFmpeg so there are no dead-air gaps)
- **Reproducible Generators:** [`scripts/generate_video.py`](../scripts/generate_video.py) and [`scripts/generate_voiceover.py`](../scripts/generate_voiceover.py)

---

## 1. What Problem Does AtlasStore Solve?

Most basic key-value stores wrap an in-memory map (`std::unordered_map`) in a simple socket server. Under real systems workloads, that fails across six core dimensions:

1. **Data loss on crash:** Unflushed RAM vanishes on process crash or power loss, and partial writes can corrupt storage files.
2. **Slow random disk writes:** Updating keys in place across disk causes random I/O bottlenecks.
3. **Expensive disk reads:** Scanning multiple on-disk files for missing keys wastes disk I/O.
4. **No ordered scans or attribute queries:** Hash tables cannot efficiently serve prefix scans (`SCAN`), key ranges (`QUERY RANGE`), or secondary attribute filters (`QUERY field=value`).
5. **Overload & race conditions under concurrency:** Unbounded queues exhaust memory, while unsynchronized memory causes races and deadlocks.
6. **Single point of failure & uneven scaling:** A single node cannot survive crashes, and naive modulo sharding (`hash(k) % N`) reshuffles nearly every key when cluster membership changes.

---

## 2. What Solution Does AtlasStore Give?

| Problem | AtlasStore Solution (C++20, Zero External Libraries) | Verified Measurement |
| --- | --- | --- |
| **Crash Durability** | CRC-32 checksummed append-only **Write-Ahead Log (`WALManager`)** with `SyncPolicy::ALWAYS` / `BATCH` / `NONE` and automatic corrupt-tail truncation. | Verified via hard `fork()` + `_exit()` crash tests (`test_crash_recovery`). |
| **Fast Disk Writes** | **LSM-Tree** write path: sequential WAL + dual-indexed **MemTable** → atomic `.tmp → fsync → rename` immutable **SSTables** + **`MinHeap`** $k$-way compaction. | **12,538 PUTs/s** (`BATCH`, 2.89 µs p50); **246 PUTs/s** (`ALWAYS fsync`, 3.64 ms p50). |
| **Fast Disk Reads** | Per-SSTable serialized **`BloomFilter`**, **sparse block index**, and thread-safe **LRU `BufferPool`** (bypassed during compaction to avoid cache pollution). | **484,511 random SSTable GETs/s** (1.27 µs p50), **78.79%** cache hit ratio, **1.00%** empirical Bloom FPR. |
| **Ordered & Secondary Queries** | Custom Robin Hood **`HashMap`** + balanced **`BPlusTree`** (doubly-linked leaves) + **`IndexManager`** secondary attribute index (`k=v;...` and flat JSON). | 1,000-key range scan in **56.66 µs**; secondary indexes rebuild deterministically on restart. |
| **Safe Concurrency** | Fixed **`ThreadPool`** with **bounded FIFO queue** backpressure, `std::shared_mutex`, RAII FDs, `poll()` timeouts, and `MSG_NOSIGNAL`. | Verified clean under **ThreadSanitizer** (0 races) and **ASan+UBSan** (0 leaks/UB) in CI. |
| **Fault Tolerance & Scaling** | **3-Node Cluster** with **Consistent Hashing** (64 vnodes/node), **Quorum Replication ($N=3, W=2, R=2$)**, **LWW Read Repair**, **Hinted Handoff**, and **Anti-Entropy Sync**. | Node shares **33.8% / 30.7% / 35.6%**; survives 1-node outage cleanly and auto-syncs recovered nodes. |

---

## 3. Modulated Narration Script (Gapless Pacing)

| Segment | Topic | Delivery / Modulation (`edge-tts`) | Spoken Script |
| --- | --- | --- | --- |
| **01** | Hook & Core Problem | Energetic, clear (`rate=+6%`, `pitch=+2Hz`) | If you build a database with just an in-memory hash map, it feels fast, until the server crashes and wipes out your data, until records outgrow memory, until users ask for range or attribute queries, or until a single machine fails and takes the entire service offline. That is the exact systems engineering problem AtlasStore solves. |
| **02** | What AtlasStore Is | Confident, authoritative (`rate=+4%`, `pitch=+0Hz`) | AtlasStore is a lightweight, persistent, distributed key-value storage and query engine written completely from scratch in C++20, with zero third-party library dependencies. Every data structure, storage component, network frame, and distributed protocol is implemented directly in clean, modular C++. |
| **03** | LSM-Tree Write & Durability Solution | Crisp, measured (`rate=+5%`, `pitch=+1Hz`) | On a single node, AtlasStore solves durability and write speed with an LSM-tree storage engine. Every put, update, or delete first hits a CRC-32 checksummed Write-Ahead Log, so even an abrupt process crash recovers cleanly and truncates corrupted trailing bytes. Writes land in a dual-indexed MemTable backed by a custom Robin Hood HashMap for constant-time lookups and a custom B-Plus Tree for sorted prefix scans, range queries, and secondary attribute indexes. When memory reaches its threshold, AtlasStore flushes sorted records atomically to immutable binary SSTables on disk, and compacts them using a custom Min-Heap k-way merge that reclaims overwrites and deletion tombstones. |
| **04** | Read Speed & Verified Benchmarks | Lifted, emphatic (`rate=+6%`, `pitch=+3Hz`) | To solve slow disk reads, every SSTable embeds a serialized Bloom filter that rejects missing keys with zero disk I/O at a measured one percent false-positive rate, a sparse block index that jumps straight to one target block, and a thread-safe LRU Buffer Pool that caches hot blocks while bypassing compaction scans to prevent cache pollution. In reproducible benchmarks, single-node random SSTable reads hit four hundred eighty-four thousand operations per second at a one point two seven microsecond median latency, with a seventy-eight point eight percent buffer pool hit ratio. |
| **05** | Concurrency & 3-Node Distributed Solution | Dynamic, focused (`rate=+5%`, `pitch=+1Hz`) | For concurrency and scale, each node runs a POSIX TCP server with length-prefixed binary framing and a bounded-queue thread pool that applies backpressure instead of running out of memory. Across the cluster, a router partitions keys across three storage nodes using sixty-four virtual nodes per server on a sixty-four-bit consistent hash ring, balancing key ownership around thirty-three percent per node. Every operation uses tunable Dynamo-style quorums with N equals three, W equals two, and R equals two. If Node three crashes, reads and writes keep succeeding on Nodes one and two while the router queues hinted handoffs. The moment Node three comes back online, health checks detect recovery, replay queued hints, and run anti-entropy peer sync so the node catches up automatically, while read repair heals stale replicas on the fly. |
| **06** | Engineering Rigor & Honest Trade-Offs | Warm, grounded (`rate=+3%`, `pitch=-1Hz`) | Nothing in AtlasStore is faked. All six unit, crash-recovery, concurrency, networking, and distributed test suites pass automatically in GitHub Actions across Release builds, AddressSanitizer with UBSan, and ThreadSanitizer with zero data races and zero memory leaks. The documentation also openly analyzes real trade-offs, including why fsync-per-write lowers throughput from twelve thousand five hundred to two hundred forty-six writes per second, why coarse-grained reader-writer locking limits in-memory multi-threaded write scaling, and why last-write-wins quorums deliver tunable eventual consistency rather than linearizability. Check out the repository, architecture diagrams, and reproducible benchmarks on GitHub. |

---

## 4. Live Terminal Commands to Pair with the Voiceover

```bash
# 1. Start 3 storage nodes + quorum router (N=3, W=2, R=2)
./build/atlas_node --id node1 --port 7001 --data /tmp/demo/n1 &
./build/atlas_node --id node2 --port 7002 --data /tmp/demo/n2 &
./build/atlas_node --id node3 --port 7003 --data /tmp/demo/n3 &
./build/atlas_router --port 7000 \
  --nodes node1=127.0.0.1:7001,node2=127.0.0.1:7002,node3=127.0.0.1:7003 \
  --rf 3 --w 2 --r 2 &

# 2. Demonstrate CRUD, prefix scan, range query, and secondary index query
./build/atlas_cli --port 7000 --cmd 'HEALTH'
./build/atlas_cli --port 7000 --cmd 'PUT emp:001 "team=storage;role=sde"'
./build/atlas_cli --port 7000 --cmd 'PUT emp:002 "team=storage;role=principal"'
./build/atlas_cli --port 7000 --cmd 'SCAN emp:'
./build/atlas_cli --port 7000 --cmd 'QUERY team=storage'

# 3. Simulate Node 3 failure, keep writing with W=2 quorum, then restart Node 3
pkill -f "atlas_node --id node3"
./build/atlas_cli --port 7000 --cmd 'PUT emp:003 "team=distributed;role=sde"'
./build/atlas_cli --port 7000 --cmd 'GET emp:003'
./build/atlas_node --id node3 --port 7003 --data /tmp/demo/n3 &
sleep 2
./build/atlas_cli --port 7000 --cmd 'HEALTH'
./build/atlas_cli --port 7001 --cmd 'STATS'
```
