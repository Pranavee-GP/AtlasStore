# Distributed Systems Architecture & Consistency Semantics

AtlasStore extends its single-node LSM storage engine into a multi-node distributed key-value store inspired by publicly documented principles from Amazon Dynamo (consistent hashing, virtual nodes, tunable quorum replication, hinted handoff, read repair, and anti-entropy recovery).

> **Scope Disclaimer:** AtlasStore is an independent educational C++20 systems project—not an Amazon product or a production replacement for DynamoDB.

---

## 1. Cluster Topology & Partitioning

- **Storage Nodes (`Node` / `atlas_node`):** Independent TCP servers (default 3 local nodes on ports `7001`, `7002`, `7003`) each owning an isolated `Database` directory (`WAL` + `SSTables`).
- **Coordinator / Router (`ClusterRouter` / `atlas_router`):** Accepts client requests on port `7000`, hashes keys onto `ConsistentHashRing` (64 virtual nodes per physical node), computes each key's preference list of $N$ distinct physical nodes, and orchestrates quorum RPCs.
- **Data Partitioning vs. Replication:**
  - **Partitioning (sharding)** distributes key ownership across the 64-bit hash ring (`node1`, `node2`, `node3`) so storage and read/write load spread horizontally (measured 33.79% / 30.67% / 35.55% primary ownership across 50,000 keys).
  - **Replication** copies each key to the first $N$ distinct physical nodes clockwise from `hash64(key)` so the system tolerates up to $N - \max(W, R)$ node failures without losing availability.

---

## 2. Tunable Quorum Semantics (`N`, `W`, `R`)

Configured via `ClusterConfig` (default: **$N = 3$, $W = 2$, $R = 2$**):

- **Write Quorum (`W`):** `ReplicationManager::replicated_put` / `replicated_delete` sends `REPL_PUT` / `REPL_DELETE` with a coordinator-assigned monotonic microsecond timestamp `ts` to all $N$ preference-list nodes.
  - Succeeds if `acks >= W`.
  - Returns `StatusCode::QUORUM_FAILED` if `acks < W` (e.g., when 2 of 3 nodes are down).
  - Any unreachable replica gets a queued `Hint` in `RecoveryManager`.
- **Read Quorum (`R`):** `ReplicationManager::replicated_get` sends `REPL_GET` to preference-list nodes.
  - Succeeds if `responses >= R`; otherwise returns `StatusCode::QUORUM_FAILED`.
  - Selects the record with the **highest timestamp** (Last-Write-Wins / LWW) among responding replicas.
  - When `enable_read_repair = true`, pushes the winning version to any responding replica that returned an older version or `MISSING` (`metrics.read_repairs++`).

### Quorum Intersection ($W + R > N$) vs. Linearizability

With default $N=3, W=2, R=2$, any write quorum of 2 nodes overlaps any read quorum of 2 nodes in at least 1 replica. **However, AtlasStore explicitly does NOT claim linearizability (strict strong consistency):**

1. **Clock skew across coordinators:** Timestamps use local coordinator `now_micros()`. If multiple independent coordinators run on hosts with skewed wall clocks, LWW can discard a causally later write with an earlier timestamp.
2. **Failed partial writes (sloppy visibility):** If a write succeeds on 1 node and fails on 2 (`QUORUM_FAILED` returned to the client), that 1 node still holds the write; a subsequent read touching that node + 1 healthy node could observe the uncommitted write unless a full two-phase consensus protocol (Raft/Paxos) is used.
3. **Read-modify-write races on `UPDATE`:** `replicated_update()` checks existence via `quorum_read_record()` followed by `replicated_put()` without distributed compare-and-swap (CAS) locking, so concurrent `UPDATE` + `DELETE` requests race under LWW.
4. **Scatter-gather queries (`SCAN`, `QUERY_RANGE`, `QUERY_INDEX`):** Require `responded >= R` healthy nodes and merge results by highest LWW timestamp. If a node holding unique keys is down and `rf < num_nodes`, scatter-gather reflects only reachable nodes.

Accordingly, AtlasStore provides **tunable quorum-based eventual consistency with LWW conflict resolution, read repair, hinted handoff, and anti-entropy sync**—not linearizability.

---

## 3. Core Trade-Offs Explained

### Strong Consistency vs. Eventual Consistency
- **Strong consistency (e.g., Raft/Paxos leader replication):** Guarantees linearizable reads/writes and eliminates LWW silent overwrites, at the cost of leader bottlenecks, cross-AZ consensus round trips, and unavailability during minority partitions.
- **Tunable eventual consistency (AtlasStore):** Allows lowering $W$ or $R$ for lower latency or higher availability during node failures (with $N=3, W=2, R=2$ surviving any 1 node outage), trading strict linearizability for operational simplicity and fault tolerance.

### Availability vs. Consistency (CAP / PACELC)
- Under a network partition (`P`) that splits 3 nodes into $\{N_1\}$ and $\{N_2, N_3\}$:
  - A coordinator reaching $\{N_2, N_3\}$ achieves quorum ($2 \ge W, R$) and stays available.
  - A coordinator isolated on $\{N_1\}$ fails quorum ($1 < W, R$) and refuses reads/writes (`QUORUM_FAILED`) rather than serving/accepting uncoordinated divergent state.
  - If configured with $W=1, R=1$, availability is maximized at the expense of stale reads and split-brain divergence.

### Failure Detection Limitations
- `NodeManager` probes nodes periodically using TCP `HEALTH` RPCs with bounded timeouts (`rpc_timeout_ms`).
- By the FLP/asynchronous-network limitation, a timed-out `HEALTH` probe cannot distinguish a **crashed process** from a **slow garbage pause, congested network, or asymmetric partition**. AtlasStore therefore treats `DOWN` status conservatively: it still attempts bounded-retry RPCs and relies on idempotent LWW timestamps when nodes recover.

### Retries & Idempotency
- `ReplicationManager::call_with_retry()` retries failed replica RPCs up to `max_retries` times with linear backoff (15 ms, 30 ms, ...).
- Because `REPL_PUT(key, val, ts)` and `REPL_DELETE(key, ts)` carry an immutable coordinator timestamp `ts`, and `StorageEngine::put_with_timestamp` / `del_with_timestamp` ignore writes with older timestamps, **retries, hint replays, read repairs, and anti-entropy pushes are safely idempotent**.

### Replica Recovery Mechanisms
1. **Hinted Handoff (`RecoveryManager::replay_hints`):** Replays missed mutations queued while a replica was unreachable as soon as `NodeManager` detects a `DOWN -> UP` transition.
2. **Anti-Entropy Peer Sync (`RecoveryManager::sync_replica_from_peers`):** Exports records (`SYNC_EXPORT`) from healthy peers, filters keys belonging to the recovering node's preference list on `ConsistentHashRing`, selects the newest LWW version per key, and pushes them to the recovering node. This catches up replicas even if the coordinator restarted and lost in-memory hints.
3. **Read Repair (`ReplicationManager::quorum_read_record`):** Heals stale replicas lazily on read paths.

---

## 4. Verified Distributed Failure & Performance Results

### Integration Test (`tests/test_distributed.cpp`)
`ThreeNodeClusterQuorumFailureAndRecovery` starts 3 live TCP storage nodes and verifies:
- Quorum `PUT`, `GET`, `SCAN`, and `QUERY_INDEX` with all 3 nodes healthy.
- Stopping `node3` -> `HEALTH` marks `node3=DOWN`, quorum writes/updates/deletes continue on `node1`+`node2`, hints queue for `node3`.
- Stopping `node2` as well -> `PUT` and `GET` return `StatusCode::QUORUM_FAILED`.
- Restarting `node2` and `node3` -> health check detects recovery, hints replay + anti-entropy sync populate `node3`, verified directly via `node3->database().get(...)`.
- Read repair -> stale value injected on `node1` is automatically repaired on quorum `GET` (`metrics.read_repairs >= 1`).

### Measured 3-Node Local Cluster Performance (`atlas_bench`, loopback TCP, `N=3, W=2, R=2`)

| Operation | Throughput | p50 Latency | p95 Latency | p99 Latency |
| --- | --- | --- | --- | --- |
| Quorum `PUT` (`N=3, W=2`, 300 ops) | 1,213.79 ops/s | 489.64 µs | 1,175.83 µs | 10,803.60 µs |
| Quorum `GET` (`N=3, R=2`, 300 ops) | 2,082.15 ops/s | 415.83 µs | 828.10 µs | 1,039.35 µs |

*(Each quorum operation currently opens per-RPC TCP connections to all 3 replicas sequentially; adding persistent per-node RPC connection pools and parallel fan-out is a straightforward latency optimization.)*
