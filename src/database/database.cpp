#include "atlas/database/database.hpp"

namespace atlas {

Database::Database(StorageConfig config)
    : metrics_(std::make_shared<MetricsCollector>()),
      engine_(std::make_unique<StorageEngine>(std::move(config), metrics_.get())) {}

Database::Database(
    std::unique_ptr<IStorageEngine> engine, std::shared_ptr<MetricsCollector> metrics)
    : metrics_(metrics ? std::move(metrics) : std::make_shared<MetricsCollector>()),
      engine_(std::move(engine)) {}

Database::~Database() {
    close();
}

Status Database::open() {
    return engine_->open();
}

void Database::close() {
    if (engine_) {
        engine_->close();
    }
}

Status Database::put(const Key& key, const Value& value) {
    return engine_->put(key, value);
}

Status Database::put_with_timestamp(const Key& key, const Value& value, Timestamp ts) {
    return engine_->put_with_timestamp(key, value, ts);
}

Result<Value> Database::get(const Key& key) const {
    return engine_->get(key);
}

Result<std::optional<Record>> Database::get_record(const Key& key) const {
    return engine_->get_record(key);
}

Status Database::update(const Key& key, const Value& value) {
    return engine_->update(key, value);
}

Status Database::del(const Key& key) {
    return engine_->del(key);
}

Status Database::del_with_timestamp(const Key& key, Timestamp ts) {
    return engine_->del_with_timestamp(key, ts);
}

Result<bool> Database::exists(const Key& key) const {
    return engine_->exists(key);
}

Result<std::vector<KeyValue>> Database::scan_prefix(
    const std::string& prefix, size_t limit) const {
    return engine_->scan_prefix(prefix, limit);
}

Result<std::vector<KeyValue>> Database::range_query(
    const Key& start_key, const Key& end_key, size_t limit) const {
    return engine_->range_query(start_key, end_key, limit);
}

Result<std::vector<KeyValue>> Database::query_index(
    const std::string& field, const std::string& value, size_t limit) const {
    return engine_->query_index(field, value, limit);
}

Result<std::vector<Record>> Database::export_all_records() const {
    return engine_->export_all_records();
}

Status Database::flush() {
    return engine_->flush();
}

Status Database::compact() {
    return engine_->compact();
}

EngineStats Database::stats() const {
    return engine_->stats();
}

}  // namespace atlas
