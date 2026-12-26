#include "atlas/storage/compaction.hpp"
#include "atlas/ds/min_heap.hpp"

#include <optional>
#include <vector>

namespace atlas {

namespace {

struct MergeCursor {
    size_t table_rank;  // 0 = newest table
    size_t rec_idx;
    const Record* rec;
};

struct MergeCursorLess {
    bool operator()(const MergeCursor& a, const MergeCursor& b) const {
        if (a.rec->key != b.rec->key) {
            return a.rec->key < b.rec->key;
        }
        if (a.rec->timestamp != b.rec->timestamp) {
            return a.rec->timestamp > b.rec->timestamp;
        }
        return a.table_rank < b.table_rank;
    }
};

}  // namespace

Result<CompactionResult> CompactionManager::compact(
    const std::vector<std::shared_ptr<SSTableReader>>& tables,
    uint64_t output_table_id,
    const std::string& output_path,
    bool drop_tombstones,
    size_t sparse_interval,
    double bloom_fpr) {
    CompactionResult result;
    result.input_tables = tables.size();
    if (tables.empty()) {
        return result;
    }

    std::vector<std::vector<Record>> runs;
    runs.reserve(tables.size());
    for (const auto& table : tables) {
        auto read_res = table->read_all();
        if (!read_res.ok()) {
            return read_res.status();
        }
        result.input_records += read_res.value().size();
        runs.push_back(read_res.take_value());
    }

    MinHeap<MergeCursor, MergeCursorLess> heap;
    heap.reserve(runs.size());
    for (size_t i = 0; i < runs.size(); ++i) {
        if (!runs[i].empty()) {
            heap.push(MergeCursor{i, 0, &runs[i][0]});
        }
    }

    std::vector<Record> merged;
    std::optional<Key> last_key;

    while (!heap.empty()) {
        MergeCursor cur = heap.pop();
        const Record& rec = *cur.rec;

        if (last_key.has_value() && *last_key == rec.key) {
            ++result.dropped_overwrites;
        } else {
            last_key = rec.key;
            if (rec.tombstone && drop_tombstones) {
                ++result.dropped_tombstones;
            } else {
                merged.push_back(rec);
            }
        }

        size_t next_idx = cur.rec_idx + 1;
        if (next_idx < runs[cur.table_rank].size()) {
            heap.push(MergeCursor{cur.table_rank, next_idx, &runs[cur.table_rank][next_idx]});
        }
    }

    result.output_records = merged.size();
    if (!merged.empty()) {
        auto write_res = SSTableWriter::write(
            output_table_id, output_path, merged, sparse_interval, bloom_fpr);
        if (!write_res.ok()) {
            return write_res.status();
        }
        result.output_meta = write_res.take_value();
    }
    return result;
}

}  // namespace atlas
