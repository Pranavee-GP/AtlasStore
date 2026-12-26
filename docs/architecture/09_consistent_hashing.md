# 9. Consistent Hashing and Partition Assignment

Each physical storage node registers 64 virtual nodes (`node_id#0..63`) hashed onto a 64-bit ring via FNV-1a + Murmur3 `fmix64`. Walking clockwise collects `N` distinct physical nodes as the key's preference list.

```mermaid
flowchart LR
    KEY["Client Key (e.g. acct:42)"]
    HASH["hash64(key) -> 64-bit Token T"]
    LB["Binary Search lower_bound(ring_, T)"]

    subgraph RING["64-bit Consistent Hash Ring (192 Virtual Nodes = 3 x 64)"]
        V1["Token A (node2#17) -> Primary Replica"]
        V2["Token B (node2#41) -> Skipped (same physical node)"]
        V3["Token C (node3#05) -> Replica 2"]
        V4["Token D (node1#52) -> Replica 3"]
        V1 --> V2 --> V3 --> V4 -->|"Wrap around 2^64 -> 0"| V1
    end

    PREF["Preference List (RF=3): [node2, node3, node1]"]

    KEY --> HASH --> LB --> V1
    V4 --> PREF
```
