# 3. PUT Request Sequence Diagram

End-to-end execution of a single-node `PUT key value` request from `atlas_cli` through TCP framing, worker dispatch, WAL durability, MemTable insertion, secondary indexing, and optional MemTable flush.

```mermaid
sequenceDiagram
    participant Client as atlas_cli / TcpClient
    participant Server as TcpServer
    participant Pool as ThreadPool
    participant Router as RequestRouter
    participant Engine as StorageEngine
    participant WAL as WALManager
    participant Mem as MemTable
    participant Idx as IndexManager
    participant Disk as SSTableWriter

    Client->>Server: TCP Frame [len][PUT key value]
    Server->>Pool: try_submit(handle_client)
    Pool->>Router: route(Request PUT)
    Router->>Engine: put(key, value)
    Engine->>Engine: acquire unique_lock(rw_lock_)
    Engine->>WAL: append(PUT, key, value, ts)
    WAL->>WAL: CRC32 + write() + SyncPolicy fsync
    WAL-->>Engine: LSN
    Engine->>Mem: put(key, value, ts)
    Engine->>Idx: index_record(key, value)
    alt memtable.byte_size() >= memtable_max_bytes
        Engine->>Disk: SSTableWriter::write(sorted snapshot)
        Disk-->>Engine: atomic rename + fsync SSTable
        Engine->>Mem: clear()
        Engine->>WAL: reset()
    end
    Engine-->>Router: Status::Ok()
    Router-->>Pool: Response(OK)
    Pool-->>Client: TCP Frame [len][OK]
```
