# Data Structures and Algorithms

Every core data structure in AtlasStore is implemented from scratch in C++20 under `include/atlas/ds/` and validated with unit tests in `tests/test_data_structures.cpp` and microbenchmarks in `src/apps/atlas_bench.cpp`.

---

## 1. Hash Map (`atlas::HashMap<K, V, Hash>`)

- **File:** `include/atlas/ds/hash_map.hpp`
- **Why it is needed:** Provides fast point lookups in `MemTable::point_index_`, `LruCache::index_`, `BufferPool::table_keys_`, and `IndexManager::reverse_entries_`.
- **How it works:** Contiguous open-addressing array with power-of-two capacity, a Murmur3-style 64-bit hash avalanche mixer, **Robin Hood linear probing** (displacing entries with smaller probe-sequence length `dist` to bound variance), dynamic rehashing at load factor $\alpha > 0.75$, and **backward-shift deletion** (eliminating tombstones that otherwise degrade probe chains over time).
- **Complexity & Assumptions:**
  - Average `put` / `get` / `erase`: $O(1)$ amortized **assuming** uniform hash distribution after mixing and load factor bounded by $\alpha \le 0.75$.
  - Worst-case `put` / `get` / `erase`: $O(N)$ during a rehash resize or under adversarial hash collisions.
  - Space: $O(N)$ with capacity $C \in [N/0.75, 2N/0.75]$.
- **Trade-offs:** Better CPU cache locality and lower allocator overhead than chaining (`std::unordered_map`), at the cost of non-stable element pointers/references across rehashes.
- **Tests:** `HashMapCrudAndRehash`, `HashMapRandomizedAgainstStdMap` (20,000 randomized insert/update/erase operations checked against `std::unordered_map`).

---

## 2. B+ Tree (`atlas::BPlusTree<K, V, Order>`)

- **File:** `include/atlas/ds/bplus_tree.hpp`
- **Why it is needed:** Enables ordered primary scans (`SCAN`, `QUERY RANGE`), sorted `MemTable` snapshots for SSTable flushing, and composite secondary index prefix lookups in `IndexManager`.
- **How it works:** Balanced multi-way search tree (default `Order = 32`, configurable via template parameter) where internal nodes store routing keys only, all key-value pairs reside in leaves, and leaf nodes form a doubly-linked list (`next`/`prev`). Insertions split overflowing nodes upward; deletions rebalance underflowing nodes via left/right sibling borrowing or sibling merges, collapsing the root when height shrinks.
- **Complexity & Assumptions:**
  - `put` / `get` / `erase`: $O(\log_B N)$ node traversals and $O(B \log_B N)$ intra-node shifts/comparisons (for fixed branching factor $B = \text{Order}$, $O(\log N)$ assuming constant-time key comparison; for strings of length $L$, $O(L \log N)$).
  - `range_query` / `scan_prefix` returning $K$ items: $O(\log_B N + K)$ by descending to the first matching leaf and scanning linked leaves sequentially without revisiting internal nodes.
  - Space: $O(N)$ with leaf utilization $\ge 50\%$ after splits/merges.
- **Trade-offs:** Slightly slower single-key lookups than `HashMap`, but supports ordered iteration and range/prefix scans that hash tables cannot perform efficiently. Higher branching factor improves cache locality per tree level at the cost of slightly larger `std::vector` shifts on node mutation.
- **Tests:** `BPlusTreeSmallOrderStressAndInvariants` (using `Order = 4` to force deep splits, borrows, merges, and root collapses across 1,000 shuffled inserts/updates/deletes with full structural invariant validation via `validate_invariants()`), `BPlusTreeStringPrefixScan`.

---

## 3. LRU Cache (`atlas::LruCache<K, V>`)

- **File:** `include/atlas/ds/lru_cache.hpp`
- **Why it is needed:** Powers `BufferPool` to cache frequently accessed SSTable data blocks in memory and reduce POSIX `pread()` disk I/O.
- **How it works:** Combines an `std::list<std::pair<K, V>>` (maintaining recency order from MRU head to LRU tail) with `atlas::HashMap<K, ListIter>` for constant-time lookup. Cache hits splice the node to the head; insertions past capacity evict the tail. Tracks `hits`, `misses`, `evictions`, and `hit_ratio`.
- **Complexity & Assumptions:**
  - Average `get` / `put` / `erase`: $O(1)$ **assuming** uniform hashing in the backing `HashMap` (worst-case $O(C)$ on hash collision or rehash).
  - Space: $O(C)$ where $C$ is cache capacity.
- **Trade-offs:** Predictable recency eviction and exact hit/miss tracking, at the cost of per-entry doubly-linked list pointer overhead (16 bytes/node) and susceptibility to sequential scan pollution—which AtlasStore explicitly mitigates by bypassing `BufferPool` during sequential compaction reads (`SSTableReader::read_all(false)`).
- **Tests:** `LruCacheEvictionAndHitRatio`.

---

## 4. Bloom Filter (`atlas::BloomFilter`)

- **File:** `include/atlas/ds/bloom_filter.hpp`
- **Why it is needed:** Stored inside every SSTable file to reject point lookups for absent keys with zero disk reads (`bloom_rejections` metric).
- **How it works:** Computes optimal bit-array length $m = \lceil -n \ln p / (\ln 2)^2 \rceil$ and hash count $k = \text{clamp}(\text{round}((m/n)\ln 2), 1, 16)$ for expected item count $n$ and target false positive rate $p$. Uses Kirsch-Mitzenmacher double hashing $g_i(x) = (h_1(x) + i \cdot h_2(x)) \bmod m$ built from two independently seeded FNV-1a + `fmix64` hashes (with $h_2$ forced odd). Supports binary serialization/deserialization for SSTable persistence.
- **Complexity & Assumptions:**
  - `add` / `might_contain`: $O(k \cdot L)$ where $k$ is hash count (~7 for $p=0.01$) and $L$ is key length ($O(1)$ for bounded key length and fixed $p$).
  - Space: $O(m)$ bits ($\approx 9.58$ bits/key at $p = 0.01$; measured 59,907 bytes for 50,000 keys).
- **Trade-offs:** Guarantees **zero false negatives** and tiny memory footprint, but permits a bounded false positive rate (~1%) and does not support deletions (which fits immutable SSTables naturally).
- **Tests:** `BloomFilterZeroFalseNegativesAndLowFpr` (verifies 0 false negatives on 5,000 inserted keys, empirical FPR < 3% on 10,000 absent keys, and binary serialization round-trip).

---

## 5. Binary Min-Heap Priority Queue (`atlas::MinHeap<T, Compare>`)

- **File:** `include/atlas/ds/min_heap.hpp`
- **Why it is needed:** Drives $k$-way sorted merge in `CompactionManager::compact()` and live multi-table merges (`scan_prefix`, `range_query`, `export_all_records`) in `StorageEngine`.
- **How it works:** Implicit binary heap stored contiguously in `std::vector<T>` with parent at `(i-1)/2` and children at `2i+1`, `2i+2`. Uses customizable comparator `Compare` so SSTable compaction orders cursors by `(key ASC, timestamp DESC, table_rank ASC)`.
- **Complexity & Assumptions:**
  - `top`: $O(1)$.
  - `push` / `pop`: $O(\log k)$ where $k$ is the number of active SSTable/MemTable runs in the heap (for $R$ total records merged across $k$ runs, total merge cost is $O(R \log k)$).
  - Space: $O(k)$ heap entries (contiguous array, zero per-node heap allocations).
- **Trade-offs:** Superior cache locality compared to pointer-based trees; does not support arbitrary element search or decrease-key (unneeded for $k$-way merge).
- **Tests:** `MinHeapOrdering`, plus end-to-end compaction tests in `test_storage_engine.cpp`.

---

## 6. Consistent Hash Ring (`atlas::ConsistentHashRing`)

- **File:** `include/atlas/ds/consistent_hash.hpp`
- **Why it is needed:** Partitions keys evenly across storage nodes and computes Dynamo-style preference lists of $N$ distinct physical nodes while minimizing key movement during membership changes.
- **How it works:** Maps each physical node to $V$ virtual nodes (`node_id#0..V-1`, default $V=64$) hashed onto a 64-bit ring via FNV-1a + `fmix64`, stored in a sorted contiguous `std::vector<RingEntry>`. Lookup performs `std::lower_bound` with wrap-around; `get_preference_list(key, rf)` walks clockwise skipping duplicate physical nodes until `rf` unique nodes are collected.
- **Complexity & Assumptions:**
  - `get_node`: $O(\log(M \cdot V))$ where $M$ is physical node count and $V$ is virtual nodes per node.
  - `get_preference_list(key, N)`: $O(\log(M \cdot V) + V \cdot N)$ worst case, $O(\log(M \cdot V) + N)$ expected.
  - `add_node` / `remove_node`: $O(M \cdot V \log(M \cdot V))$ (infrequent topology-change path).
  - Space: $O(M \cdot V)$.
- **Trade-offs:** Virtual nodes dramatically reduce key-distribution skew (measured 33.79% / 30.67% / 35.55% across 3 nodes on 50,000 keys) and limit reassignment to $\approx 1/(M+1)$ keys on node addition, at the cost of a slightly larger ring table.
- **Tests:** `ConsistentHashRingBalanceAndReassignment`.

---

## 7. Theoretical vs. Measured Performance Comparison

Measured on Ubuntu 24.04.5 LTS (WSL2, Linux 6.18, 8 vCPUs), GCC 13.3.0 `-O2`, via `./build/atlas_bench` with $N = 50{,}000$ operations on an idle system:

| Data Structure | Operation | Theoretical Complexity (with assumptions) | Measured Throughput | Measured Avg Cost | Empirical Notes |
| --- | --- | --- | --- | --- | --- |
| `HashMap<string,int>` | `put` | $O(1)$ amortized ($\alpha \le 0.75$, uniform hash) | 2,000,162 ops/s | 0.50 µs/op | Includes dynamic rehashes from cap=16 to 131,072 |
| `HashMap<string,int>` | `get` | $O(1)$ avg (uniform hash, string len $L$) | 22,951,920 ops/s | 0.04 µs/op | Contiguous open addressing hits L2/L3 cache |
| `BPlusTree<string,int,32>` | `put` | $O(\log_{32} N)$ | 8,301,181 ops/s | 0.12 µs/op | Sequential keys trigger right-edge splits (height = 4) |
| `BPlusTree<string,int,32>` | `get` | $O(\log_{32} N)$ | 10,041,895 ops/s | 0.10 µs/op | ~4 levels of binary search over 31-key vectors |
| `BPlusTree<string,int,32>` | `range_query` (1,000 keys) | $O(\log_{32} N + K)$ | — | 56.66 µs total | 0.057 µs/key via linked leaf traversal |
| `LruCache<int,int>(4096)` | mixed `get`/`put` | $O(1)$ avg | 28,239,892 ops/s | 0.04 µs/op | 76.89% cache hit ratio on uniform [0, 5000] |
| `BloomFilter(p=0.01)` | `add` | $O(k)$ ($k = 7$) | 27,853,431 ops/s | 0.04 µs/op | 59,907 bytes (~9.58 bits/key) |
| `BloomFilter(p=0.01)` | `might_contain` (absent) | $O(k)$ (short-circuits on first 0 bit) | 14,282,368 ops/s | 0.07 µs/op | Empirical FPR = **1.00%** on 50,000 disjoint keys |
| `MinHeap<int>` | `push` + `pop` pair | $O(\log N)$ | 20,689,601 pairs/s | 0.05 µs/pair | Contiguous `std::vector` heap |
| `ConsistentHashRing(64vn)` | `get_node` | $O(\log(M \cdot V))$ ($M=3, V=64$) | 15,064,661 ops/s | 0.07 µs/op | Node shares: 33.79%, 30.67%, 35.55% |
