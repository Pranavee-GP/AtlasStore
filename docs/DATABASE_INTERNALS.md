# Database Internals

AtlasStore implements an LSM-tree (Log-Structured Merge-Tree) storage engine (`StorageEngine`) designed for sequential append-only writes, crash durability via Write-Ahead Logging, immutable sorted on-disk SSTables, $k$-way merge compaction, LRU block caching, and secondary attribute indexing.

---

## 1. Write-Ahead Log (`WALManager`)

- **Files:** `include/atlas/storage/wal_manager.hpp`, `src/storage/wal_manager.cpp`
- **Role:** Every mutating operation (`PUT`, `UPDATE`, `DELETE`) is appended to `atlas.wal` **before** updating the in-memory `MemTable`.

### Binary Record Format (Little-Endian)

```text
+------------+------------+------------+------+------------+------------+------------+---------+-----------+
| magic (4B) | crc32 (4B) |  lsn (8B)  | op1B |  ts (8B)   | klen (4B)  | vlen (4B)  | key ... | value ... |
+------------+------------+------------+------+------------+------------+------------+---------+-----------+
|<------------------------ 33-byte Fixed Header ------------------------->|<- klen ->|<- vlen -->|
```

- `magic`: `0x4154574C` (`"ATWL"`)
- `crc32`: IEEE 802.3 CRC-32 computed over `[lsn..value]`
- `lsn`: strictly monotonic 64-bit Log Sequence Number
- `op`: `1 = PUT`, `2 = DELETE`
- `ts`: 64-bit microsecond logical/wall timestamp

### Durability & Flush Policies (`SyncPolicy`)

| Policy | Behavior | Durability Guarantee | Measured Write Throughput |
| --- | --- | --- | --- |
| `SyncPolicy::ALWAYS` | Calls `fsync(fd)` after every record append. | Survives process crash and OS power loss (assuming storage honors flush barriers). | 246.45 ops/s (p50 = 3.64 ms) |
| `SyncPolicy::BATCH` (default) | Writes via `write()` immediately; calls `fsync(fd)` every `wal_batch_sync_ops` writes (default 32/64). | Survives process crash immediately (in OS page cache); up to $N-1$ recent ops exposed on sudden machine power loss. | 12,538.33 ops/s (p50 = 2.89 µs, p99 = 4.05 ms) |
| `SyncPolicy::NONE` | Writes via `write()`; relies on OS dirty-page writeback. | Survives process crash; does not guarantee durability on power loss. | Highest throughput (CPU/memory bound) |

### Crash Recovery & Corrupt-Tail Handling

During `StorageEngine::open()`:
1. `WALManager::replay()` reads sequentially from offset 0.
2. Each record is validated for magic number, valid op byte, sane payload bounds, full length within file size, and exact CRC-32 match.
3. If an incomplete or corrupted trailing record is encountered (e.g., crash mid-`write()`), replay stops cleanly at the last valid boundary, truncates the corrupt tail via `ftruncate(fd, last_valid_offset)` + `fsync(fd)`, records `WalRecoveryStats`, and resumes appending cleanly.
4. WAL truncation (`WALManager::reset()`) occurs **only after** a flushed SSTable has been `fsync()`ed and atomically renamed into place.

---

## 2. MemTable (`MemTable`)

- **Files:** `include/atlas/storage/memtable.hpp`, `src/storage/memtable.cpp`
- **Design:** Dual-indexed in-memory write buffer protected by `std::shared_mutex`:
  - `atlas::HashMap<Key, Record>` for $O(1)$ average point lookups.
  - `atlas::BPlusTree<Key, Record, 32>` for sorted `scan_prefix`, `range_query`, and sorted `snapshot_sorted()` during SSTable flushes.
- **Deletion Markers (Tombstones):** Deleting a key inserts `Record{key, "", ts, tombstone=true}` so lookups stop at the MemTable and shadow older versions still residing in immutable SSTables on disk.
- **Flush Trigger:** When `memtable_->byte_size() >= config_.memtable_max_bytes`, `StorageEngine` flushes a sorted snapshot to a new immutable SSTable and resets the WAL.

---

## 3. SSTable (`SSTableWriter` / `SSTableReader`)

- **Files:** `include/atlas/storage/sstable.hpp`, `src/storage/sstable.cpp`
- **Atomic Persistence:** Written to `sst_<id>.sst.tmp`, flushed with `fsync(fd)`, atomically published via POSIX `rename()` to `sst_<id>.sst`, followed by `fsync()` on the parent directory. Any leftover `*.tmp` files from an interrupted flush or compaction are deleted on startup.

### Binary File Layout

```text
+-------------------------------------------------------+
| Data Block 0  (N sorted records, N = sparse_interval) |
| Data Block 1                                          |
| ...                                                   |
| Data Block B-1                                        |
+-------------------------------------------------------+
| Sparse Index Block                                    |
|   [num_blocks: 4B]                                    |
|   repeat num_blocks:                                  |
|     [first_key_len: 4B][first_key][offset: 8B][sz:4B] |
+-------------------------------------------------------+
| Bloom Filter Block                                    |
|   [bit_count: 8B][hash_count: 4B][bitset bytes]       |
+-------------------------------------------------------+
| Fixed 64-Byte Footer                                  |
|   [index_offset: 8B][index_size: 8B]                  |
|   [bloom_offset: 8B][bloom_size: 8B]                  |
|   [entry_count: 8B][min_ts: 8B][max_ts: 8B]           |
|   [magic: 4B = "ATSS"][footer_crc32: 4B]              |
+-------------------------------------------------------+
```

### Point Lookup Path
1. Query `BloomFilter::might_contain(key)` in memory. If false, return immediately with zero disk I/O (`metrics.bloom_rejections++`).
2. Binary search `sparse_index_` to locate the single data block whose `first_key <= key`.
3. Look up `(table_id, block_offset)` in `BufferPool`. On cache miss, execute thread-safe positional `pread()` and insert the immutable `BlockBuffer` into `BufferPool`.
4. Decode the block's records and scan for an exact key match.

### High-Watermark Write Fast Path
To preserve strict append-only LSM write performance (zero disk reads on normal `PUT`), `StorageEngine` tracks `max_ts_` (the maximum timestamp observed across all SSTables and WAL records). Monotonic local writes (`ts > max_ts_`) bypass disk reads completely; only out-of-order replicated writes (`ts <= max_ts_`) perform a per-key LWW timestamp comparison against existing state.

---

## 4. Compaction (`CompactionManager`)

- **Files:** `include/atlas/storage/compaction.hpp`, `src/storage/compaction.cpp`
- **Trigger:** Automatically runs when `sstables_.size() >= config_.compaction_trigger_tables` (default 4), or on explicit `COMPACT`.
- **Algorithm:**
  1. Reads all input SSTables ordered newest-to-oldest (`read_all(use_cache=false)` so sequential compaction scans do not pollute the hot `BufferPool` LRU cache).
  2. Performs a $k$-way merge using `atlas::MinHeap` ordered by `(key ASC, timestamp DESC, table_rank ASC)`.
  3. Emits only the newest version of each key (`dropped_overwrites` discards stale values).
  4. Because AtlasStore currently compacts all existing SSTables together (full compaction), deletion tombstones are safely dropped (`drop_tombstones = true`) since no older SSTables remain below the compacted output.
  5. Writes the new SSTable atomically (`.tmp` -> `fsync` -> `rename`), opens the new `SSTableReader`, swaps the active table vector, invalidates old table entries in `BufferPool`, and unlinks old `.sst` files **only after** the new SSTable is durable and active.

---

## 5. Buffer Pool (`BufferPool`)

- **Files:** `include/atlas/storage/buffer_pool.hpp`, `src/storage/buffer_pool.cpp`
- Caches immutable SSTable data blocks as `std::shared_ptr<const std::vector<uint8_t>>` using `atlas::LruCache`.
- Tracks `hits`, `misses`, `evictions`, and `hit_ratio` (measured **78.79%** hit ratio with **484,511 GET ops/s** and **1.27 µs** p50 latency on 10,000 random SSTable reads in `atlas_bench`).
- Invalidates all cached blocks belonging to obsolete SSTables upon compaction.

---

## 6. Secondary Indexing (`IndexManager`)

- **Files:** `include/atlas/storage/index_manager.hpp`, `src/storage/index_manager.cpp`
- Extracts structured attributes from values formatted as either semicolon-separated pairs (`team=storage;role=sde`) or flat JSON objects (`{"team":"storage","role":"sde"}`).
- Indexes composite keys `field + '\x1f' + value + '\x1f' + primary_key` in `atlas::BPlusTree` and tracks reverse mappings in `atlas::HashMap` so `UPDATE` and `DELETE` remove stale index entries immediately.
- Rebuilt deterministically from live merged records during `StorageEngine::open()`.

---

## 7. Verified Recovery & Explicit Non-Goals

### Verified Recovery Tests (`tests/test_crash_recovery.cpp`)
- **`WalCorruptTailTruncationAndRecovery`**: Appends garbage/partial bytes to `atlas.wal`, reopens `StorageEngine`, verifies corrupt tail truncation, exact recovery of all 51 valid records, and clean subsequent writes.
- **`ProcessCrashSimulationViaForkAndHardExit`**: Forks a child process, writes 120 keys across SSTable flushes and WAL, updates and deletes keys, then terminates abruptly with `_exit(99)` (skipping destructors and `close()`). The parent reopens the directory and verifies 100% consistency.

### Explicit Non-Goals (Honest Scope Boundaries)
- **No multi-key ACID transactions or MVCC snapshots:** Operations are atomic per single key under `rw_lock_`, not across multi-key transactions (`BEGIN`/`COMMIT`/`ROLLBACK` are not implemented).
- **No leveled LSM compaction tiers (L0/L1/L2):** Compaction currently performs full size-tiered merging of all SSTables into one compacted SSTable; multi-level overlapping-range compaction is a clear future extension for larger-than-RAM datasets.
- **No crash-safe incremental secondary index files:** Secondary indexes are rebuilt in memory on startup by scanning live records rather than stored in separate on-disk index files.
