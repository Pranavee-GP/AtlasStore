# Object-Oriented Design & C++20 Architecture

AtlasStore is engineered in idiomatic C++20 with explicit ownership boundaries, narrow polymorphic interfaces, RAII resource management, and composition over deep inheritance hierarchies.

---

## 1. Abstraction & Interfaces

Interfaces are introduced strictly where multiple interchangeable implementations or architectural boundaries exist—never as speculative boilerplate:

| Interface | File | Concrete Implementations | Purpose |
| --- | --- | --- | --- |
| `IStorageEngine` | `include/atlas/storage/storage_engine.hpp` | `StorageEngine` (LSM-tree) | Decouples `Database` facade from underlying storage engine layout (allows substituting in-memory or B-tree engines in tests). |
| `IBufferPool` | `include/atlas/storage/buffer_pool.hpp` | `BufferPool` (LRU) | Decouples `SSTableReader` from cache eviction policy (e.g., LRU vs. Clock/LFU). |
| `IIndex` | `include/atlas/storage/index_manager.hpp` | `IndexManager` (B+ tree composite index) | Isolates secondary attribute indexing and extraction from core key-value persistence. |
| `IRequestHandler` | `include/atlas/network/request_handler.hpp` | `LocalRequestHandler`, `ClusterRouter` | Allows the exact same `TcpServer` + `RequestRouter` stack to serve either a single storage node (`atlas_node`) or a distributed quorum coordinator (`atlas_router`). |

---

## 2. Encapsulation

- **Private invariants & locked state:** Every concurrency-sensitive component (`WALManager`, `MemTable`, `BufferPool`, `IndexManager`, `StorageEngine`, `ThreadPool`, `ConnectionManager`, `NodeManager`, `RecoveryManager`) keeps its internal data structures and synchronization primitives `private`, exposing only validated, thread-safe methods.
- **Explicit error values (`Status` / `Result<T>`):** Expected runtime errors (`NOT_FOUND`, `INVALID_ARGUMENT`, `QUORUM_FAILED`, `TIMEOUT`, `IO_ERROR`) are returned explicitly via `atlas::Status` and `atlas::Result<T>` (`include/atlas/common/status.hpp`) rather than thrown as exceptions across I/O or network boundaries.
- **Validation at the boundary:** `StorageConfig::validate()`, `ClusterConfig::validate()`, `RequestRouter::validate_request()`, and `StorageEngine::validate_key/value()` reject malformed input before mutating state.

---

## 3. Inheritance vs. Composition

AtlasStore keeps inheritance **one level deep** (pure virtual interface -> concrete implementation) and builds complex systems via **composition**:

- `StorageEngine` **composes** `WALManager`, `MemTable`, `BufferPool`, `IndexManager`, and `std::vector<std::shared_ptr<SSTableReader>>`.
- `MemTable` **composes** `atlas::HashMap<Key, Record>` (fast point lookup) and `atlas::BPlusTree<Key, Record, 32>` (ordered scans and sorted flushes).
- `Node` **composes** `Database`, `LocalRequestHandler`, `RequestRouter`, and `TcpServer`.
- `ClusterRouter` **composes** `NodeManager`, `RecoveryManager`, `ReplicationManager`, and `MetricsCollector`.
- `TcpServer` **composes** `ConnectionManager`, `ThreadPool`, and `RequestRouter`.

No concrete class inherits from another concrete class, avoiding fragile base-class coupling and object slicing.

---

## 4. Polymorphism

- **Runtime polymorphism (`virtual`)** is used at coarse architectural seams (`IRequestHandler::handle`, `IStorageEngine`, `IBufferPool`, `IIndex`) where call frequency is per-request or per-block and virtual dispatch overhead (~1–2 ns) is negligible relative to locking or I/O.
- **Compile-time polymorphism (templates & C++20 `requires` clauses)** is used in hot data structures (`HashMap<K,V,Hash>`, `BPlusTree<K,V,Order>`, `LruCache<K,V>`, `MinHeap<T,Compare>`) to enable full inlining, contiguous value storage, and zero vtable indirection.

---

## 5. SOLID Principles Applied

| Principle | Concrete Evidence in AtlasStore |
| --- | --- |
| **Single Responsibility (SRP)** | `WALManager` handles durability log I/O only; `SSTableWriter`/`SSTableReader` handle immutable on-disk tables only; `CompactionManager` performs $k$-way merge only; `Protocol` handles wire framing only; `ConnectionManager` tracks sockets only. |
| **Open/Closed (OCP)** | Adding a new eviction policy (`IBufferPool`), storage backend (`IStorageEngine`), or request execution mode (`IRequestHandler`) requires zero changes to `SSTableReader`, `Database`, or `TcpServer`. |
| **Liskov Substitution (LSP)** | `LocalRequestHandler` and `ClusterRouter` both honor `IRequestHandler::handle(Request)` contracts identically, allowing `atlas_cli` and `TcpServer` to treat single-node and distributed endpoints interchangeably. |
| **Interface Segregation (ISP)** | Separate narrow interfaces (`IStorageEngine`, `IBufferPool`, `IIndex`, `IRequestHandler`) avoid forcing unrelated consumers to depend on methods they do not use. |
| **Dependency Inversion (DIP)** | `Database` depends on `IStorageEngine`, `RequestRouter` depends on `IRequestHandler`, and `SSTableReader` depends on `IBufferPool`, all injected through constructors. |

---

## 6. Object Ownership & Memory Safety

- **Exclusive ownership (`std::unique_ptr`)**: `BPlusTree::Node` children, `Database::engine_`, `StorageEngine` sub-components (`wal_`, `memtable_`, `buffer_pool_`, `index_manager_`), and `Node` components (`db_`, `server_`).
- **Shared immutable ownership (`std::shared_ptr`)**:
  - `BlockBuffer = std::shared_ptr<const std::vector<uint8_t>>`: cached SSTable blocks are immutable once read; readers hold a shared reference safely even if the block is evicted from `BufferPool` while being decoded.
  - `std::shared_ptr<SSTableReader>`: readers and compaction hold references cleanly.
  - `std::shared_ptr<IRequestHandler>` / `std::shared_ptr<RequestRouter>`: shared between `Node`/`atlas_router` and `TcpServer`.
- **Non-owning raw pointers**: Explicitly restricted to observer/sibling links whose lifetimes strictly outlive the observer (`BPlusTree::Node::next/prev` sibling pointers owned by parent `unique_ptr`, optional `MetricsCollector*` and `IBufferPool*` observers).
- **RAII for OS resources**:
  - POSIX file descriptors in `WALManager`, `SSTableReader`, `TcpServer`, and `TcpClient` are closed unconditionally in destructors.
  - Non-copyable resource classes delete copy constructor and copy assignment (`WALManager`, `SSTableReader`, `StorageEngine`, `ThreadPool`, `TcpServer`, `Node`, `ClusterRouter`), with move semantics provided where transferable (`TcpClient`).
  - `std::lock_guard`, `std::unique_lock`, and `std::shared_lock` guarantee exception-safe mutex release.
- **Sanitizer verification**: Verified leak-free and UB-free under GCC 13 AddressSanitizer + UndefinedBehaviorSanitizer (`-fsanitize=address,undefined`) and data-race-free under ThreadSanitizer (`-fsanitize=thread`).
