#pragma once

#include "atlas/common/types.hpp"
#include "atlas/ds/bplus_tree.hpp"
#include "atlas/ds/hash_map.hpp"

#include <cstddef>
#include <limits>
#include <optional>
#include <shared_mutex>
#include <vector>

namespace atlas {

// Thread-safe in-memory write buffer backed by HashMap (O(1) point lookup)
// and BPlusTree (ordered iteration, prefix scan, range query, and SSTable flush).
class MemTable {
public:
    MemTable() = default;

    void put(const Key& key, const Value& value, Timestamp ts);
    void del(const Key& key, Timestamp ts);

    std::optional<Record> get(const Key& key) const;
    std::vector<Record> scan_prefix(
        const std::string& prefix,
        size_t limit = std::numeric_limits<size_t>::max()) const;
    std::vector<Record> range_query(
        const Key& start_key,
        const Key& end_key,
        size_t limit = std::numeric_limits<size_t>::max()) const;

    // Returns all entries in sorted key order (including tombstones) for SSTable flush.
    std::vector<Record> snapshot_sorted() const;

    void clear();

    size_t size() const;
    size_t byte_size() const;
    bool empty() const;

private:
    void upsert_locked(const Record& rec);

    mutable std::shared_mutex mu_;
    HashMap<Key, Record> point_index_;
    BPlusTree<Key, Record, 32> ordered_index_;
    size_t byte_size_ = 0;
};

}  // namespace atlas
