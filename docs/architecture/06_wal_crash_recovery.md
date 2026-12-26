# 6. WAL Crash Recovery Flow

Recovery state machine executed during `StorageEngine::open()` after an abrupt process crash or power loss.

```mermaid
flowchart TD
    START["StorageEngine::open()"]
    SCAN_DIR["Scan data_dir for sst_*.sst and *.tmp files"]
    CLEAN_TMP["Delete incomplete *.tmp files from interrupted flush/compaction"]
    OPEN_SST["Open SSTables sorted newest-to-oldest, verify footer magic & CRC32"]
    OPEN_WAL["Open atlas.wal and start replay at offset = 0"]
    READ_HDR["Read 33-byte WAL header"]
    CHK_VALID{"Magic == ATWL, bounds valid, CRC32 matches?"}
    APPLY["Apply PUT or DELETE tombstone to MemTable, advance offset"]
    MORE{"offset < file_size?"}
    TRUNC["ftruncate(fd, last_valid_offset) + fsync()"]
    REBUILD_IDX["Rebuild IndexManager secondary BPlusTree from live merged records"]
    READY["Engine Open & Ready"]

    START --> SCAN_DIR --> CLEAN_TMP --> OPEN_SST --> OPEN_WAL --> MORE
    MORE -->|"Yes"| READ_HDR --> CHK_VALID
    CHK_VALID -->|"Yes"| APPLY --> MORE
    CHK_VALID -->|"No (corrupt or truncated tail)"| TRUNC --> REBUILD_IDX
    MORE -->|"No (clean EOF)"| REBUILD_IDX --> READY
```
