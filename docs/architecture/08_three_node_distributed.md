# 8. Three-Node Distributed Architecture

Default local or containerized 3-node AtlasStore topology with a stateless-metadata `ClusterRouter` coordinator enforcing tunable quorum replication (`N=3, W=2, R=2`).

```mermaid
flowchart TD
    CLI["Client / atlas_cli"]
    RTR["atlas_router (TcpServer + ClusterRouter)"]

    NM["NodeManager (ConsistentHashRing + Health Checker)"]
    RM["ReplicationManager (Quorum N=3, W=2, R=2 + Read Repair)"]
    REC["RecoveryManager (Hinted Handoff + Anti-Entropy Sync)"]

    N1["Node 1 (127.0.0.1:7001) -> Database + WAL + SSTables"]
    N2["Node 2 (127.0.0.1:7002) -> Database + WAL + SSTables"]
    N3["Node 3 (127.0.0.1:7003) -> Database + WAL + SSTables"]

    CLI -->|"TCP Framed Request"| RTR
    RTR --> NM
    RTR --> RM
    RTR --> REC

    RM -->|"REPL_PUT / REPL_GET / REPL_DELETE"| N1
    RM -->|"REPL_PUT / REPL_GET / REPL_DELETE"| N2
    RM -->|"REPL_PUT / REPL_GET / REPL_DELETE"| N3

    NM -.->|"Periodic HEALTH ping"| N1
    NM -.->|"Periodic HEALTH ping"| N2
    NM -.->|"Periodic HEALTH ping"| N3

    REC -.->|"Hint replay & SYNC_EXPORT"| N1
    REC -.->|"Hint replay & SYNC_EXPORT"| N2
    REC -.->|"Hint replay & SYNC_EXPORT"| N3
```
