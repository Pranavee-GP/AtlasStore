#include "atlas/storage/storage_engine.hpp"
#include "atlas/ds/min_heap.hpp"
#include "atlas/storage/compaction.hpp"

#include <algorithm>
#include <filesystem>
#include <iomanip>
#include <mutex>
#include <sstream>
#include <unistd.h>

namespace fs = std::filesystem;

namespace atlas {

namespace {

struct LiveMergeCursor {
    size_t source_rank;  // 0 = MemTable, 1..N = SSTables newest-to-oldest
    size_t idx;
    const Record* rec;
};

struct LiveMergeLess {
    bool operator()(const LiveMergeCursor& a, const LiveMergeCursor& b) const {
        if (a.rec->key != b.rec->key) {
            return a.rec->key < b.rec->key;
        }
        if (a.rec->timestamp != b.rec->timestamp) {
            return a.rec->timestamp > b.rec->timestamp;
        }
        return a.source_rank < b.source_rank;
    }
};

std::vector<Record> merge_sorted_runs(const std::vector<std::vector<Record>>& runs) {
    MinHeap<LiveMergeCursor, LiveMergeLess> heap;
    heap.reserve(runs.size());
    for (size_t i = 0; i < runs.size(); ++i) {
        if (!runs[i].empty()) {
            heap.push(LiveMergeCursor{i, 0, &runs[i][0]});
        }
    }
    std::vector<Record> merged;
    std::optional<Key> last_key;
    while (!heap.empty()) {
        LiveMergeCursor cur = heap.pop();
        const Record& rec = *cur.rec;
        if (!last_key.has_value() || *last_key != rec.key) {
            last_key = rec.key;
            merged.push_back(rec);
        }
        size_t next = cur.idx + 1;
        if (next < runs[cur.source_rank].size()) {
            heap.push(LiveMergeCursor{cur.source_rank, next, &runs[cur.source_rank][next]});
        }
    }
    return merged;
}

}  // namespace

StorageEngine::StorageEngine(StorageConfig config, MetricsCollector* external_metrics)
    : config_(std::move(config)) {
    if (external_metrics) {
        metrics_ = external_metrics;
    } else {
        owned_metrics_ = std::make_unique<MetricsCollector>();
        metrics_ = owned_metrics_.get();
    }
}

StorageEngine::~StorageEngine() {
    close();
}

std::string StorageEngine::sstable_path(uint64_t table_id) const {
    std::ostringstream oss;
    oss << config_.data_dir << "/sst_" << std::setw(8) << std::setfill('0') << table_id << ".sst";
    return oss.str();
}

Status StorageEngine::open() {
    std::unique_lock<std::shared_mutex> lock(rw_lock_);
    if (is_open_) {
        return Status::Ok();
    }
    Status valid = config_.validate();
    if (!valid.ok()) {
        return valid;
    }

    std::error_code ec;
    fs::create_directories(config_.data_dir, ec);
    if (ec) {
        return Status::IoError("failed to create data_dir: " + ec.message());
    }

    buffer_pool_ = std::make_unique<BufferPool>(config_.buffer_pool_capacity, metrics_);
    memtable_ = std::make_unique<MemTable>();
    index_manager_ = std::make_unique<IndexManager>();
    wal_ = std::make_unique<WALManager>(
        config_.data_dir + "/atlas.wal",
        config_.wal_sync_policy,
        config_.wal_batch_sync_ops,
        metrics_);

    Status st = load_existing_sstables_locked();
    if (!st.ok()) {
        return st;
    }

    st = wal_->open();
    if (!st.ok()) {
        return st;
    }

    auto replay_res = wal_->replay([this](const WalRecord& rec) {
        if (rec.timestamp > max_ts_) {
            max_ts_ = rec.timestamp;
        }
        if (rec.op == WalOp::PUT) {
            memtable_->put(rec.key, rec.value, rec.timestamp);
        } else {
            memtable_->del(rec.key, rec.timestamp);
        }
    });
    if (!replay_res.ok()) {
        return replay_res.status();
    }
    last_recovery_ = replay_res.take_value();

    rebuild_secondary_index_locked();
    is_open_ = true;
    return Status::Ok();
}

void StorageEngine::close() {
    std::unique_lock<std::shared_mutex> lock(rw_lock_);
    if (!is_open_) {
        return;
    }
    if (wal_) {
        wal_->close();
    }
    sstables_.clear();
    if (buffer_pool_) {
        buffer_pool_->clear();
    }
    is_open_ = false;
}

Status StorageEngine::load_existing_sstables_locked() {
    sstables_.clear();
    std::vector<std::pair<uint64_t, std::string>> discovered;

    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(config_.data_dir, ec)) {
        if (!entry.is_regular_file()) {
            continue;
        }
        std::string fname = entry.path().filename().string();
        if (fname.size() > 4 && fname.substr(fname.size() - 4) == ".tmp") {
            fs::remove(entry.path(), ec);
            continue;
        }
        if (fname.rfind("sst_", 0) == 0 && fname.size() > 8 &&
            fname.substr(fname.size() - 4) == ".sst") {
            std::string num_str = fname.substr(4, fname.size() - 8);
            try {
                uint64_t id = std::stoull(num_str);
                discovered.emplace_back(id, entry.path().string());
            } catch (...) {
                continue;
            }
        }
    }
    if (ec) {
        return Status::IoError("failed to list data_dir: " + ec.message());
    }

    // Sort newest (highest ID) first
    std::sort(discovered.begin(), discovered.end(), [](const auto& a, const auto& b) {
        return a.first > b.first;
    });

    for (const auto& [id, path] : discovered) {
        auto reader_res = SSTableReader::open(id, path, buffer_pool_.get(), metrics_);
        if (!reader_res.ok()) {
            return reader_res.status();
        }
        if (reader_res.value()->meta().max_ts > max_ts_) {
            max_ts_ = reader_res.value()->meta().max_ts;
        }
        sstables_.push_back(reader_res.take_value());
        if (id >= next_table_id_) {
            next_table_id_ = id + 1;
        }
    }
    return Status::Ok();
}

void StorageEngine::rebuild_secondary_index_locked() {
    index_manager_->clear();
    std::vector<std::vector<Record>> runs;
    runs.reserve(1 + sstables_.size());
    runs.push_back(memtable_->snapshot_sorted());
    for (const auto& sst : sstables_) {
        auto all = sst->read_all();
        if (all.ok()) {
            runs.push_back(all.take_value());
        }
    }
    auto merged = merge_sorted_runs(runs);
    for (const auto& rec : merged) {
        if (!rec.tombstone) {
            index_manager_->index_record(rec.key, rec.value);
        }
    }
}

Status StorageEngine::validate_key(const Key& key) const {
    if (key.empty()) {
        return Status::InvalidArgument("key must not be empty");
    }
    if (key.size() > config_.max_key_bytes) {
        return Status::InvalidArgument("key exceeds max_key_bytes");
    }
    return Status::Ok();
}

Status StorageEngine::validate_value(const Value& value) const {
    if (value.size() > config_.max_value_bytes) {
        return Status::InvalidArgument("value exceeds max_value_bytes");
    }
    return Status::Ok();
}

Status StorageEngine::put(const Key& key, const Value& value) {
    return put_with_timestamp(key, value, now_micros());
}

Status StorageEngine::put_with_timestamp(const Key& key, const Value& value, Timestamp ts) {
    Status st = validate_key(key);
    if (!st.ok()) {
        return st;
    }
    st = validate_value(value);
    if (!st.ok()) {
        return st;
    }

    std::unique_lock<std::shared_mutex> lock(rw_lock_);
    if (!is_open_) {
        return Status::Unavailable("storage engine is closed");
    }

    // Enforce Last-Write-Wins without penalizing normal monotonic writes with disk reads.
    if (ts <= max_ts_) {
        auto cur_res = get_record_locked(key);
        if (!cur_res.ok()) {
            return cur_res.status();
        }
        if (cur_res.value().has_value() && cur_res.value()->timestamp > ts) {
            return Status::Ok();
        }
    } else {
        max_ts_ = ts;
    }

    auto wal_res = wal_->append(WalOp::PUT, key, value, ts);
    if (!wal_res.ok()) {
        return wal_res.status();
    }

    memtable_->put(key, value, ts);
    index_manager_->index_record(key, value);
    metrics_->inc_puts();

    if (memtable_->byte_size() >= config_.memtable_max_bytes) {
        Status flush_st = flush_locked();
        if (!flush_st.ok()) {
            return flush_st;
        }
    }
    return Status::Ok();
}

Status StorageEngine::update(const Key& key, const Value& value) {
    Status st = validate_key(key);
    if (!st.ok()) {
        return st;
    }
    st = validate_value(value);
    if (!st.ok()) {
        return st;
    }

    std::unique_lock<std::shared_mutex> lock(rw_lock_);
    if (!is_open_) {
        return Status::Unavailable("storage engine is closed");
    }

    auto existing = get_record_locked(key);
    if (!existing.ok()) {
        return existing.status();
    }
    if (!existing.value().has_value() || existing.value()->tombstone) {
        return Status::NotFound("cannot update non-existent key: " + key);
    }

    Timestamp ts = now_micros();
    if (ts > max_ts_) {
        max_ts_ = ts;
    }
    auto wal_res = wal_->append(WalOp::PUT, key, value, ts);
    if (!wal_res.ok()) {
        return wal_res.status();
    }

    memtable_->put(key, value, ts);
    index_manager_->index_record(key, value);
    metrics_->inc_updates();

    if (memtable_->byte_size() >= config_.memtable_max_bytes) {
        Status flush_st = flush_locked();
        if (!flush_st.ok()) {
            return flush_st;
        }
    }
    return Status::Ok();
}

Status StorageEngine::del(const Key& key) {
    return del_with_timestamp(key, now_micros());
}

Status StorageEngine::del_with_timestamp(const Key& key, Timestamp ts) {
    Status st = validate_key(key);
    if (!st.ok()) {
        return st;
    }

    std::unique_lock<std::shared_mutex> lock(rw_lock_);
    if (!is_open_) {
        return Status::Unavailable("storage engine is closed");
    }

    if (ts <= max_ts_) {
        auto cur_res = get_record_locked(key);
        if (!cur_res.ok()) {
            return cur_res.status();
        }
        if (cur_res.value().has_value() && cur_res.value()->timestamp > ts) {
            return Status::Ok();
        }
    } else {
        max_ts_ = ts;
    }

    auto wal_res = wal_->append(WalOp::DELETE, key, Value{}, ts);
    if (!wal_res.ok()) {
        return wal_res.status();
    }

    memtable_->del(key, ts);
    index_manager_->remove_record(key);
    metrics_->inc_deletes();

    if (memtable_->byte_size() >= config_.memtable_max_bytes) {
        Status flush_st = flush_locked();
        if (!flush_st.ok()) {
            return flush_st;
        }
    }
    return Status::Ok();
}

Result<std::optional<Record>> StorageEngine::get_record_locked(const Key& key) const {
    auto mem_rec = memtable_->get(key);
    if (mem_rec.has_value()) {
        return mem_rec;
    }
    for (const auto& sst : sstables_) {
        auto res = sst->get(key);
        if (!res.ok()) {
            return res.status();
        }
        if (res.value().has_value()) {
            return res.value();
        }
    }
    return std::optional<Record>{std::nullopt};
}

Result<Value> StorageEngine::get(const Key& key) const {
    Status st = validate_key(key);
    if (!st.ok()) {
        return st;
    }

    std::shared_lock<std::shared_mutex> lock(rw_lock_);
    if (!is_open_) {
        return Status::Unavailable("storage engine is closed");
    }
    metrics_->inc_gets();

    auto rec_res = get_record_locked(key);
    if (!rec_res.ok()) {
        return rec_res.status();
    }
    if (!rec_res.value().has_value() || rec_res.value()->tombstone) {
        return Status::NotFound("key not found: " + key);
    }
    return rec_res.value()->value;
}

Result<std::optional<Record>> StorageEngine::get_record(const Key& key) const {
    Status st = validate_key(key);
    if (!st.ok()) {
        return st;
    }
    std::shared_lock<std::shared_mutex> lock(rw_lock_);
    if (!is_open_) {
        return Status::Unavailable("storage engine is closed");
    }
    metrics_->inc_gets();
    return get_record_locked(key);
}

Result<bool> StorageEngine::exists(const Key& key) const {
    Status st = validate_key(key);
    if (!st.ok()) {
        return st;
    }
    std::shared_lock<std::shared_mutex> lock(rw_lock_);
    if (!is_open_) {
        return Status::Unavailable("storage engine is closed");
    }
    metrics_->inc_exists();

    auto rec_res = get_record_locked(key);
    if (!rec_res.ok()) {
        return rec_res.status();
    }
    return rec_res.value().has_value() && !rec_res.value()->tombstone;
}

Result<std::vector<KeyValue>> StorageEngine::scan_prefix(
    const std::string& prefix, size_t limit) const {
    std::shared_lock<std::shared_mutex> lock(rw_lock_);
    if (!is_open_) {
        return Status::Unavailable("storage engine is closed");
    }
    metrics_->inc_scans();

    std::vector<std::vector<Record>> runs;
    runs.reserve(1 + sstables_.size());
    runs.push_back(memtable_->scan_prefix(prefix));
    for (const auto& sst : sstables_) {
        auto res = sst->scan_prefix(prefix);
        if (!res.ok()) {
            return res.status();
        }
        runs.push_back(res.take_value());
    }

    auto merged = merge_sorted_runs(runs);
    std::vector<KeyValue> out;
    for (auto& rec : merged) {
        if (!rec.tombstone) {
            out.push_back(KeyValue{std::move(rec.key), std::move(rec.value), rec.timestamp});
            if (out.size() >= limit) {
                break;
            }
        }
    }
    return out;
}

Result<std::vector<KeyValue>> StorageEngine::range_query(
    const Key& start_key, const Key& end_key, size_t limit) const {
    if (end_key < start_key) {
        return Status::InvalidArgument("end_key must be >= start_key");
    }
    std::shared_lock<std::shared_mutex> lock(rw_lock_);
    if (!is_open_) {
        return Status::Unavailable("storage engine is closed");
    }
    metrics_->inc_queries();

    std::vector<std::vector<Record>> runs;
    runs.reserve(1 + sstables_.size());
    runs.push_back(memtable_->range_query(start_key, end_key));
    for (const auto& sst : sstables_) {
        auto res = sst->range_query(start_key, end_key);
        if (!res.ok()) {
            return res.status();
        }
        runs.push_back(res.take_value());
    }

    auto merged = merge_sorted_runs(runs);
    std::vector<KeyValue> out;
    for (auto& rec : merged) {
        if (!rec.tombstone) {
            out.push_back(KeyValue{std::move(rec.key), std::move(rec.value), rec.timestamp});
            if (out.size() >= limit) {
                break;
            }
        }
    }
    return out;
}

Result<std::vector<KeyValue>> StorageEngine::query_index(
    const std::string& field, const std::string& value, size_t limit) const {
    if (field.empty()) {
        return Status::InvalidArgument("query field must not be empty");
    }
    std::shared_lock<std::shared_mutex> lock(rw_lock_);
    if (!is_open_) {
        return Status::Unavailable("storage engine is closed");
    }
    metrics_->inc_queries();

    auto matching_keys = index_manager_->query_equals(field, value, limit);
    std::vector<KeyValue> out;
    out.reserve(matching_keys.size());
    for (const auto& key : matching_keys) {
        auto rec_res = get_record_locked(key);
        if (rec_res.ok() && rec_res.value().has_value() && !rec_res.value()->tombstone) {
            out.push_back(KeyValue{key, rec_res.value()->value, rec_res.value()->timestamp});
        }
    }
    return out;
}

Result<std::vector<Record>> StorageEngine::export_all_records() const {
    std::shared_lock<std::shared_mutex> lock(rw_lock_);
    if (!is_open_) {
        return Status::Unavailable("storage engine is closed");
    }
    std::vector<std::vector<Record>> runs;
    runs.reserve(1 + sstables_.size());
    runs.push_back(memtable_->snapshot_sorted());
    for (const auto& sst : sstables_) {
        auto res = sst->read_all();
        if (!res.ok()) {
            return res.status();
        }
        runs.push_back(res.take_value());
    }
    return merge_sorted_runs(runs);
}

Status StorageEngine::flush() {
    std::unique_lock<std::shared_mutex> lock(rw_lock_);
    if (!is_open_) {
        return Status::Unavailable("storage engine is closed");
    }
    return flush_locked();
}

Status StorageEngine::flush_locked() {
    if (memtable_->empty()) {
        return Status::Ok();
    }
    auto sorted = memtable_->snapshot_sorted();
    const uint64_t new_id = next_table_id_++;
    const std::string path = sstable_path(new_id);

    auto write_res = SSTableWriter::write(
        new_id, path, sorted, config_.sstable_sparse_interval, config_.bloom_false_positive_rate);
    if (!write_res.ok()) {
        return write_res.status();
    }

    auto reader_res = SSTableReader::open(new_id, path, buffer_pool_.get(), metrics_);
    if (!reader_res.ok()) {
        return reader_res.status();
    }

    sstables_.insert(sstables_.begin(), reader_res.take_value());
    memtable_->clear();

    // Reset WAL only AFTER SSTable is durably fsynced and renamed.
    Status reset_st = wal_->reset();
    if (!reset_st.ok()) {
        return reset_st;
    }
    metrics_->inc_memtable_flushes();

    if (sstables_.size() >= config_.compaction_trigger_tables) {
        return compact_locked();
    }
    return Status::Ok();
}

Status StorageEngine::compact() {
    std::unique_lock<std::shared_mutex> lock(rw_lock_);
    if (!is_open_) {
        return Status::Unavailable("storage engine is closed");
    }
    return compact_locked();
}

Status StorageEngine::compact_locked() {
    if (sstables_.size() < 2) {
        return Status::Ok();
    }

    const uint64_t out_id = next_table_id_++;
    const std::string out_path = sstable_path(out_id);

    // Full compaction merges all current SSTables, so tombstones can be safely dropped.
    auto comp_res = CompactionManager::compact(
        sstables_,
        out_id,
        out_path,
        /*drop_tombstones=*/true,
        config_.sstable_sparse_interval,
        config_.bloom_false_positive_rate);
    if (!comp_res.ok()) {
        return comp_res.status();
    }

    std::shared_ptr<SSTableReader> new_reader;
    if (comp_res.value().output_records > 0) {
        auto open_res = SSTableReader::open(out_id, out_path, buffer_pool_.get(), metrics_);
        if (!open_res.ok()) {
            return open_res.status();
        }
        new_reader = open_res.take_value();
    }

    // Keep list of old files to unlink AFTER swapping in the new compacted SSTable.
    std::vector<std::pair<uint64_t, std::string>> old_tables;
    old_tables.reserve(sstables_.size());
    for (const auto& t : sstables_) {
        old_tables.emplace_back(t->table_id(), t->path());
    }

    sstables_.clear();
    if (new_reader) {
        sstables_.push_back(std::move(new_reader));
    }

    for (const auto& [old_id, old_path] : old_tables) {
        buffer_pool_->invalidate_table(old_id);
        ::unlink(old_path.c_str());
    }

    metrics_->inc_compactions();
    return Status::Ok();
}

EngineStats StorageEngine::stats() const {
    std::shared_lock<std::shared_mutex> lock(rw_lock_);
    EngineStats s;
    if (memtable_) {
        s.memtable_entries = memtable_->size();
        s.memtable_bytes = memtable_->byte_size();
    }
    s.sstable_count = sstables_.size();
    if (index_manager_) {
        s.secondary_index_entries = index_manager_->indexed_entry_count();
    }
    if (buffer_pool_) {
        s.buffer_pool = buffer_pool_->stats();
    }
    s.last_recovery = last_recovery_;
    if (metrics_) {
        s.metrics = metrics_->snapshot();
    }
    return s;
}

}  // namespace atlas
