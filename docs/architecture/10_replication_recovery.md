# 10. Replication and Failure Recovery Flow

Quorum write behavior during a single-node outage (`node3` down) followed by hinted handoff replay, anti-entropy synchronization, and read repair upon recovery.

```mermaid
sequenceDiagram
    participant Client as Client
    participant Router as ClusterRouter
    participant N1 as Node 1 (UP)
    participant N2 as Node 2 (UP)
    participant N3 as Node 3 (DOWN -> UP)
    participant Rec as RecoveryManager

    Client->>Router: PUT acct:42 val_v2
    Router->>N1: REPL_PUT (ts=2000)
    N1-->>Router: OK (ack 1)
    Router->>N2: REPL_PUT (ts=2000)
    N2-->>Router: OK (ack 2)
    Router->>N3: REPL_PUT (ts=2000) [retries]
    N3--xRouter: Connection refused / Timeout
    Router->>Rec: record_hint(node3, acct:42, val_v2, ts=2000)
    Router-->>Client: OK (acks=2 >= W=2)

    Note over N3: Node 3 restarts and becomes reachable
    Router->>N3: HEALTH probe
    N3-->>Router: OK (UP transition detected)
    Router->>Rec: recover_node(node3)
    Rec->>N3: Replay queued hints (REPL_PUT / REPL_DELETE)
    Rec->>N1: SYNC_EXPORT
    Rec->>N2: SYNC_EXPORT
    Rec->>N3: Push missing/newer preference-list records
    N3-->>Rec: Synchronized

    Note over Client,N3: Read Repair on stale replica
    Client->>Router: GET repair_key
    Router->>N1: REPL_GET -> (stale, ts=1000)
    Router->>N2: REPL_GET -> (fresh, ts=2000)
    Router->>N3: REPL_GET -> (fresh, ts=2000)
    Router->>N1: REPL_PUT (fresh, ts=2000) [Read Repair]
    Router-->>Client: fresh
```
