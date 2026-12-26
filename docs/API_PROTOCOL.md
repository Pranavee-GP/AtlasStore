# Wire Protocol & CLI Reference

AtlasStore exposes a binary-safe length-prefixed TCP protocol shared identically by single storage nodes (`atlas_node`) and distributed coordinators (`atlas_router`), plus an interactive/one-shot CLI client (`atlas_cli`).

---

## 1. Binary TCP Wire Protocol (`include/atlas/network/protocol.hpp`)

All multi-byte integers are unsigned **32-bit big-endian (network byte order)**. Maximum frame size is **4 MiB** (`4,194,304` bytes).

### Outer Frame
```text
+-----------------------+-----------------------------------+
| payload_len (4B BE)   | payload bytes (payload_len bytes) |
+-----------------------+-----------------------------------+
```

### Request Payload
```text
[op_len: 4B][op bytes][arg_count: 4B]
repeat arg_count times:
  [arg_len: 4B][arg bytes]
```

### Response Payload
```text
[status_code: 4B][msg_len: 4B][msg bytes][item_count: 4B]
repeat item_count times:
  [item_len: 4B][item bytes]
```

### Status Codes (`atlas::StatusCode`)

| Code | Name | Meaning |
| --- | --- | --- |
| `0` | `OK` | Operation succeeded |
| `1` | `NOT_FOUND` | Key does not exist (or was deleted) |
| `2` | `ALREADY_EXISTS` | Duplicate entity |
| `3` | `INVALID_ARGUMENT` | Empty key, invalid syntax, size limit exceeded, or wrong arg count |
| `4` | `IO_ERROR` | Disk or socket I/O failure |
| `5` | `CORRUPTION` | Checksum or framing validation failure |
| `6` | `TIMEOUT` | Connect, read, or write timed out |
| `7` | `UNAVAILABLE` | Node down, closed engine, or server backpressure limit reached |
| `8` | `QUORUM_FAILED` | Fewer than `W` or `R` replicas responded |
| `9` | `INTERNAL_ERROR` | Unexpected internal error |
| `10` | `SHUTDOWN` | Server shutting down |

---

## 2. Supported Operations

### Client Operations
| Operation | Wire Args | Response `items` |
| --- | --- | --- |
| `PUT` | `[key, value]` | `[]` |
| `GET` | `[key]` | `[value]` |
| `UPDATE` | `[key, value]` | `[]` (returns `NOT_FOUND` if key absent) |
| `DELETE` | `[key]` | `[]` |
| `EXISTS` | `[key]` | `["1"]` or `["0"]` |
| `SCAN` | `[prefix]` or `[prefix, limit]` | `[k0, v0, ts0, k1, v1, ts1, ...]` |
| `QUERY_RANGE` | `[start_key, end_key]` or `[..., limit]` | `[k0, v0, ts0, ...]` |
| `QUERY_INDEX` | `[field, value]` or `[..., limit]` | `[k0, v0, ts0, ...]` |
| `FLUSH` | `[]` | `[]` (node mode: flushes MemTable to SSTable) |
| `COMPACT` | `[]` | `[]` (node mode: compacts SSTables) |
| `STATS` | `[]` | `[formatted_metrics_string]` |
| `HEALTH` | `[]` | Node: `[node_id, "UP"]`; Router: `["node1=UP", ...]` |

### Internal Replication & Recovery RPCs (Node-to-Router)
| Operation | Wire Args | Response `items` |
| --- | --- | --- |
| `REPL_PUT` | `[key, value, timestamp]` | `[]` |
| `REPL_DELETE` | `[key, timestamp]` | `[]` |
| `REPL_GET` | `[key]` | `["LIVE"|"TOMBSTONE"|"MISSING", ts, value]` |
| `SYNC_EXPORT` | `[]` | `[k0, v0, ts0, tomb0, ...]` |

---

## 3. Running Locally (Single Node & 3-Node Cluster)

### Single-Node Server + CLI
```bash
# Terminal 1: start a single storage node
./build/atlas_node --id node1 --host 127.0.0.1 --port 7001 --data ./data/node1 --sync batch

# Terminal 2: interactive CLI
./build/atlas_cli --host 127.0.0.1 --port 7001
```

### 3-Node Distributed Cluster + Router + CLI
```bash
# Start 3 storage nodes
./build/atlas_node --id node1 --port 7001 --data ./data/node1 &
./build/atlas_node --id node2 --port 7002 --data ./data/node2 &
./build/atlas_node --id node3 --port 7003 --data ./data/node3 &

# Start distributed quorum router (N=3, W=2, R=2)
./build/atlas_router --port 7000 \
  --nodes node1=127.0.0.1:7001,node2=127.0.0.1:7002,node3=127.0.0.1:7003 \
  --rf 3 --w 2 --r 2 &

# Run CLI commands against the cluster
./build/atlas_cli --port 7000 --cmd 'PUT emp:101 "team=storage;role=sde"'
./build/atlas_cli --port 7000 --cmd 'GET emp:101'
./build/atlas_cli --port 7000 --cmd 'UPDATE emp:101 "team=storage;role=senior_sde"'
./build/atlas_cli --port 7000 --cmd 'EXISTS emp:101'
./build/atlas_cli --port 7000 --cmd 'SCAN emp:'
./build/atlas_cli --port 7000 --cmd 'QUERY team=storage'
./build/atlas_cli --port 7000 --cmd 'QUERY RANGE emp:100 emp:200'
./build/atlas_cli --port 7000 --cmd 'HEALTH'
./build/atlas_cli --port 7000 --cmd 'STATS'
./build/atlas_cli --port 7000 --cmd 'DELETE emp:101'
```
