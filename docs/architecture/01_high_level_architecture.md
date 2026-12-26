# 1. High-Level Architecture

AtlasStore follows a modular layered architecture separating client interaction, TCP transport, concurrency management, LSM-tree storage internals, and optional distributed coordination.

```mermaid
flowchart TD
    CL["Client Layer (Applications / Operators)"]
    SDK["Client SDK & CLI (TcpClient / atlas_cli)"]
    NET["Network & Request Layer (TcpServer, Protocol, ConnectionManager)"]
    ROUTER["Request Router (RequestRouter / IRequestHandler)"]
    CONC["Concurrency Manager (ThreadPool, Bounded Queue, shared_mutex)"]
    ENGINE["Storage Engine (Database -> StorageEngine)"]

    WAL["WALManager (Append-only CRC32 Log)"]
    MEM["MemTable (HashMap + BPlusTree)"]
    SST["SSTable & CompactionManager (MinHeap k-way merge)"]
    IDX["IndexManager (Secondary BPlusTree Index)"]
    BUF["BufferPool (LRU Block Cache)"]
    DISK["POSIX Disk Storage (atlas.wal, sst_*.sst)"]

    CL --> SDK
    SDK -->|"Length-prefixed TCP"| NET
    NET --> CONC
    CONC --> ROUTER
    ROUTER --> ENGINE

    ENGINE --> WAL
    ENGINE --> MEM
    ENGINE --> SST
    ENGINE --> IDX
    ENGINE --> BUF

    WAL --> DISK
    SST --> BUF
    BUF --> DISK
    SST --> DISK
```
