# 4. GET Request Sequence Diagram

End-to-end execution of a `GET key` lookup showing concurrent `shared_lock` reads, MemTable fast path, SSTable Bloom filter rejection, sparse index binary search, and LRU BufferPool caching.

```mermaid
sequenceDiagram
    participant Client as atlas_cli / TcpClient
    participant Server as TcpServer
    participant Router as RequestRouter
    participant Engine as StorageEngine
    participant Mem as MemTable
    participant SST as SSTableReader (newest..oldest)
    participant Bloom as BloomFilter
    participant Pool as BufferPool (LRU)
    participant Disk as POSIX pread()

    Client->>Server: TCP Frame [len][GET key]
    Server->>Router: route(Request GET)
    Router->>Engine: get(key)
    Engine->>Engine: acquire shared_lock(rw_lock_)
    Engine->>Mem: get(key) [HashMap O(1) avg]
    alt Found in MemTable
        Mem-->>Engine: Record (value or tombstone)
    else Not in MemTable
        loop Each SSTable newest to oldest
            Engine->>SST: get(key)
            SST->>Bloom: might_contain(key)
            alt Bloom returns false
                Bloom-->>SST: Definite miss (0 disk I/O)
            else Bloom returns true
                SST->>SST: Binary search sparse_index_
                SST->>Pool: get(table_id, block_offset)
                alt Cache Hit
                    Pool-->>SST: BlockBuffer
                else Cache Miss
                    SST->>Disk: pread(fd, block_offset, block_size)
                    Disk-->>SST: Raw block bytes
                    SST->>Pool: put(table_id, block_offset, BlockBuffer)
                end
                SST-->>Engine: Optional Record
            end
        end
    end
    Engine-->>Router: Result Value or NOT_FOUND
    Router-->>Client: TCP Frame [len][Response]
```
