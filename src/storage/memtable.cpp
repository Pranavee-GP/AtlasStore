#include "atlas/storage/memtable.hpp"

#include <mutex>

namespace atlas {

void MemTable::put(const Key& key, const Value& value, Timestamp ts) {
    std::unique_lock<std::shared_mutex> lock(mu_);
    upsert_locked(Record{key, value, ts, false});
}

void MemTable::del(const Key& key, Timestamp ts) {
    std::unique_lock<std::shared_mutex> lock(mu_);
    upsert_locked(Record{key, Value{}, ts, true});
}

void MemTable::upsert_locked(const Record& rec) {
    if (const Record* existing = point_index_.get(rec.key)) {
        size_t old_bytes = existing->key.size() + existing->value.size() + sizeof(Record);
        if (byte_size_ >= old_bytes) {
            byte_size_ -= old_bytes;
        }
    }
    point_index_.put(rec.key, rec);
    ordered_index_.put(rec.key, rec);
    byte_size_ += rec.key.size() + rec.value.size() + sizeof(Record);
}

std::optional<Record> MemTable::get(const Key& key) const {
    std::shared_lock<std::shared_mutex> lock(mu_);
    const Record* rec = point_index_.get(key);
    if (!rec) {
        return std::nullopt;
    }
    return *rec;
}

std::vector<Record> MemTable::scan_prefix(const std::string& prefix, size_t limit) const {
    std::shared_lock<std::shared_mutex> lock(mu_);
    auto pairs = ordered_index_.scan_prefix(prefix, limit);
    std::vector<Record> out;
    out.reserve(pairs.size());
    for (auto& [k, rec] : pairs) {
        out.push_back(std::move(rec));
    }
    return out;
}

std::vector<Record> MemTable::range_query(
    const Key& start_key, const Key& end_key, size_t limit) const {
    std::shared_lock<std::shared_mutex> lock(mu_);
    auto pairs = ordered_index_.range_query(start_key, end_key, limit);
    std::vector<Record> out;
    out.reserve(pairs.size());
    for (auto& [k, rec] : pairs) {
        out.push_back(std::move(rec));
    }
    return out;
}

std::vector<Record> MemTable::snapshot_sorted() const {
    std::shared_lock<std::shared_mutex> lock(mu_);
    std::vector<Record> out;
    out.reserve(ordered_index_.size());
    ordered_index_.for_each([&](const Key&, const Record& rec) {
        out.push_back(rec);
    });
    return out;
}

void MemTable::clear() {
    std::unique_lock<std::shared_mutex> lock(mu_);
    point_index_.clear();
    ordered_index_.clear();
    byte_size_ = 0;
}

size_t MemTable::size() const {
    std::shared_lock<std::shared_mutex> lock(mu_);
    return ordered_index_.size();
}

size_t MemTable::byte_size() const {
    std::shared_lock<std::shared_mutex> lock(mu_);
    return byte_size_;
}

bool MemTable::empty() const {
    std::shared_lock<std::shared_mutex> lock(mu_);
    return ordered_index_.empty();
}

}  // namespace atlas
