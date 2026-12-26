# 5. Database Write and Read Paths

Side-by-side LSM-tree write amplification / read amplification structure implemented in `StorageEngine`.

```mermaid
flowchart LR
    subgraph WRITE["Write Path (Append-Only Sequential I/O)"]
        W1["PUT / UPDATE / DELETE"]
        W2["WALManager::append (CRC32 + SyncPolicy)"]
        W3["MemTable (HashMap + BPlusTree)"]
        W4["IndexManager (Secondary BPlusTree)"]
        W5["Flush when byte_size >= threshold"]
        W6["SSTableWriter (.tmp -> fsync -> rename)"]
        W7["CompactionManager (MinHeap k-way merge)"]

        W1 --> W2 --> W3
        W3 --> W4
        W3 -->|"Threshold reached"| W5 --> W6
        W6 -->|"SSTables >= trigger"| W7
    end

    subgraph READ["Read Path (MemTable -> Newest SSTable -> Oldest SSTable)"]
        R1["GET / EXISTS / SCAN / QUERY"]
        R2["Check MemTable HashMap"]
        R3["Check SSTable BloomFilter"]
        R4["Binary Search Sparse Index"]
        R5["Check BufferPool LRU Cache"]
        R6["POSIX pread() Data Block"]

        R1 --> R2
        R2 -->|"Miss"| R3
        R3 -->|"May exist"| R4 --> R5
        R5 -->|"Cache miss"| R6
        R6 -->|"Populate cache"| R5
    end
```
