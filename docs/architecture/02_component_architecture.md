# 2. Component Architecture

Class-level relationships showing interface boundaries (`IStorageEngine`, `IBufferPool`, `IIndex`, `IRequestHandler`) and composition across the C++20 codebase.

```mermaid
classDiagram
    class IRequestHandler {
        <<interface>>
        +handle(Request) Response
    }
    class LocalRequestHandler {
        -Database& db_
        +handle(Request) Response
    }
    class ClusterRouter {
        -NodeManager node_mgr_
        -ReplicationManager repl_mgr_
        -RecoveryManager recovery_mgr_
        +handle(Request) Response
    }
    class RequestRouter {
        -shared_ptr~IRequestHandler~ handler_
        +route(Request) Response
    }
    class TcpServer {
        -ConnectionManager conn_mgr_
        -ThreadPool pool_
        -shared_ptr~RequestRouter~ router_
    }
    class Database {
        -unique_ptr~IStorageEngine~ engine_
        -shared_ptr~MetricsCollector~ metrics_
    }
    class IStorageEngine {
        <<interface>>
        +put(key, val) Status
        +get(key) Result
        +scan_prefix(prefix) Result
        +query_index(field, val) Result
    }
    class StorageEngine {
        -WALManager wal_
        -MemTable memtable_
        -BufferPool buffer_pool_
        -IndexManager index_manager_
        -vector~SSTableReader~ sstables_
    }
    class IBufferPool {
        <<interface>>
        +get(table_id, offset) BlockBuffer
        +put(table_id, offset, data) void
    }
    class IIndex {
        <<interface>>
        +index_record(key, val) void
        +query_equals(field, val) vector~Key~
    }

    IRequestHandler <|.. LocalRequestHandler
    IRequestHandler <|.. ClusterRouter
    TcpServer --> RequestRouter
    RequestRouter --> IRequestHandler
    LocalRequestHandler --> Database
    Database --> IStorageEngine
    IStorageEngine <|.. StorageEngine
    StorageEngine --> WALManager
    StorageEngine --> MemTable
    StorageEngine --> IBufferPool
    StorageEngine --> IIndex
    StorageEngine --> SSTableReader
    IBufferPool <|.. BufferPool
    IIndex <|.. IndexManager
```
