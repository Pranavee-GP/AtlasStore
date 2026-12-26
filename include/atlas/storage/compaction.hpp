#pragma once

#include "atlas/common/status.hpp"
#include "atlas/storage/sstable.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace atlas {

struct CompactionResult {
    SSTableMeta output_meta;
    size_t input_tables = 0;
    size_t input_records = 0;
    size_t output_records = 0;
    size_t dropped_overwrites = 0;
    size_t dropped_tombstones = 0;
};

// Performs k-way merge compaction across SSTables using atlas::MinHeap.
class CompactionManager {
public:
    // Input tables must be ordered newest-to-oldest (tables[0] has highest precedence).
    static Result<CompactionResult> compact(
        const std::vector<std::shared_ptr<SSTableReader>>& tables,
        uint64_t output_table_id,
        const std::string& output_path,
        bool drop_tombstones,
        size_t sparse_interval = 16,
        double bloom_fpr = 0.01);
};

}  // namespace atlas
