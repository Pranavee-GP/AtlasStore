#include "atlas/storage/sstable.hpp"
#include "atlas/common/crc32.hpp"

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <sys/stat.h>
#include <unistd.h>

namespace atlas {

namespace {

void append_u32(std::vector<uint8_t>& buf, uint32_t v) {
    buf.push_back(static_cast<uint8_t>(v & 0xFFU));
    buf.push_back(static_cast<uint8_t>((v >> 8U) & 0xFFU));
    buf.push_back(static_cast<uint8_t>((v >> 16U) & 0xFFU));
    buf.push_back(static_cast<uint8_t>((v >> 24U) & 0xFFU));
}

void append_u64(std::vector<uint8_t>& buf, uint64_t v) {
    for (int i = 0; i < 8; ++i) {
        buf.push_back(static_cast<uint8_t>((v >> (8 * i)) & 0xFFU));
    }
}

uint32_t decode_u32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8U) |
           (static_cast<uint32_t>(p[2]) << 16U) |
           (static_cast<uint32_t>(p[3]) << 24U);
}

uint64_t decode_u64(const uint8_t* p) {
    uint64_t v = 0;
    for (int i = 0; i < 8; ++i) {
        v |= (static_cast<uint64_t>(p[i]) << (8 * i));
    }
    return v;
}

Status write_all_fd(int fd, const uint8_t* data, size_t len) {
    size_t written = 0;
    while (written < len) {
        ssize_t n = ::write(fd, data + written, len - written);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            return Status::IoError(std::string("SSTable write failed: ") + std::strerror(errno));
        }
        written += static_cast<size_t>(n);
    }
    return Status::Ok();
}

void fsync_parent_dir(const std::string& path) {
    std::filesystem::path parent = std::filesystem::path(path).parent_path();
    if (parent.empty()) {
        return;
    }
    int dir_fd = ::open(parent.c_str(), O_RDONLY | O_DIRECTORY);
    if (dir_fd >= 0) {
        (void)::fsync(dir_fd);
        ::close(dir_fd);
    }
}

}  // namespace

Result<SSTableMeta> SSTableWriter::write(
    uint64_t table_id,
    const std::string& final_path,
    const std::vector<Record>& sorted_records,
    size_t sparse_interval,
    double bloom_fpr) {
    if (sorted_records.empty()) {
        return Status::InvalidArgument("cannot write empty SSTable");
    }
    if (sparse_interval == 0) {
        sparse_interval = 16;
    }

    const std::string tmp_path = final_path + ".tmp";
    int fd = ::open(tmp_path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) {
        return Status::IoError(
            "failed to create temp SSTable " + tmp_path + ": " + std::strerror(errno));
    }

    BloomFilter bloom(sorted_records.size(), bloom_fpr);
    std::vector<SparseIndexEntry> index_entries;
    std::vector<uint8_t> block_buf;
    block_buf.reserve(8192);

    uint64_t offset = 0;
    Timestamp min_ts = sorted_records.front().timestamp;
    Timestamp max_ts = sorted_records.front().timestamp;

    auto flush_block = [&](const Key& first_key) -> Status {
        if (block_buf.empty()) {
            return Status::Ok();
        }
        Status st = write_all_fd(fd, block_buf.data(), block_buf.size());
        if (!st.ok()) {
            return st;
        }
        index_entries.push_back(
            SparseIndexEntry{first_key, offset, static_cast<uint32_t>(block_buf.size())});
        offset += block_buf.size();
        block_buf.clear();
        return Status::Ok();
    };

    Key block_first_key;
    size_t records_in_block = 0;

    for (const auto& rec : sorted_records) {
        if (records_in_block == 0) {
            block_first_key = rec.key;
        }
        bloom.add(rec.key);
        min_ts = std::min(min_ts, rec.timestamp);
        max_ts = std::max(max_ts, rec.timestamp);

        append_u32(block_buf, static_cast<uint32_t>(rec.key.size()));
        append_u32(block_buf, static_cast<uint32_t>(rec.value.size()));
        block_buf.push_back(rec.tombstone ? 1U : 0U);
        append_u64(block_buf, rec.timestamp);
        block_buf.insert(block_buf.end(), rec.key.begin(), rec.key.end());
        block_buf.insert(block_buf.end(), rec.value.begin(), rec.value.end());
        ++records_in_block;

        if (records_in_block >= sparse_interval) {
            Status st = flush_block(block_first_key);
            if (!st.ok()) {
                ::close(fd);
                ::unlink(tmp_path.c_str());
                return st;
            }
            records_in_block = 0;
        }
    }
    if (records_in_block > 0) {
        Status st = flush_block(block_first_key);
        if (!st.ok()) {
            ::close(fd);
            ::unlink(tmp_path.c_str());
            return st;
        }
    }

    // Serialize sparse index block
    const uint64_t index_offset = offset;
    std::vector<uint8_t> index_buf;
    append_u32(index_buf, static_cast<uint32_t>(index_entries.size()));
    for (const auto& entry : index_entries) {
        append_u32(index_buf, static_cast<uint32_t>(entry.first_key.size()));
        index_buf.insert(index_buf.end(), entry.first_key.begin(), entry.first_key.end());
        append_u64(index_buf, entry.block_offset);
        append_u32(index_buf, entry.block_size);
    }
    Status st = write_all_fd(fd, index_buf.data(), index_buf.size());
    if (!st.ok()) {
        ::close(fd);
        ::unlink(tmp_path.c_str());
        return st;
    }
    const uint64_t index_size = index_buf.size();
    offset += index_size;

    // Serialize Bloom filter block
    const uint64_t bloom_offset = offset;
    std::vector<uint8_t> bloom_buf = bloom.serialize();
    st = write_all_fd(fd, bloom_buf.data(), bloom_buf.size());
    if (!st.ok()) {
        ::close(fd);
        ::unlink(tmp_path.c_str());
        return st;
    }
    const uint64_t bloom_size = bloom_buf.size();
    offset += bloom_size;

    // Fixed 64-byte footer
    std::vector<uint8_t> footer;
    footer.reserve(kFooterSize);
    append_u64(footer, index_offset);
    append_u64(footer, index_size);
    append_u64(footer, bloom_offset);
    append_u64(footer, bloom_size);
    append_u64(footer, static_cast<uint64_t>(sorted_records.size()));
    append_u64(footer, min_ts);
    append_u64(footer, max_ts);
    append_u32(footer, kFooterMagic);
    uint32_t footer_crc = crc32(footer.data(), footer.size());
    append_u32(footer, footer_crc);

    st = write_all_fd(fd, footer.data(), footer.size());
    if (!st.ok()) {
        ::close(fd);
        ::unlink(tmp_path.c_str());
        return st;
    }
    offset += footer.size();

    if (::fsync(fd) != 0) {
        int err = errno;
        ::close(fd);
        ::unlink(tmp_path.c_str());
        return Status::IoError(std::string("SSTable fsync failed: ") + std::strerror(err));
    }
    ::close(fd);

    if (::rename(tmp_path.c_str(), final_path.c_str()) != 0) {
        int err = errno;
        ::unlink(tmp_path.c_str());
        return Status::IoError(std::string("SSTable rename failed: ") + std::strerror(err));
    }
    fsync_parent_dir(final_path);

    SSTableMeta meta;
    meta.table_id = table_id;
    meta.path = final_path;
    meta.entry_count = sorted_records.size();
    meta.min_ts = min_ts;
    meta.max_ts = max_ts;
    meta.file_size = offset;
    return meta;
}

SSTableReader::~SSTableReader() {
    if (fd_ >= 0) {
        ::close(fd_);
        fd_ = -1;
    }
}

Status SSTableReader::pread_exact(uint64_t offset, uint8_t* buf, size_t len) const {
    size_t total = 0;
    while (total < len) {
        ssize_t n = ::pread(fd_, buf + total, len - total, static_cast<off_t>(offset + total));
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            return Status::IoError(std::string("SSTable pread failed: ") + std::strerror(errno));
        }
        if (n == 0) {
            return Status::Corruption("unexpected EOF while reading SSTable " + meta_.path);
        }
        total += static_cast<size_t>(n);
    }
    return Status::Ok();
}

Result<std::shared_ptr<SSTableReader>> SSTableReader::open(
    uint64_t table_id,
    const std::string& path,
    IBufferPool* buffer_pool,
    MetricsCollector* metrics) {
    int fd = ::open(path.c_str(), O_RDONLY);
    if (fd < 0) {
        return Status::IoError("failed to open SSTable " + path + ": " + std::strerror(errno));
    }

    struct stat st{};
    if (::fstat(fd, &st) != 0) {
        int err = errno;
        ::close(fd);
        return Status::IoError(std::string("fstat SSTable failed: ") + std::strerror(err));
    }

    const uint64_t file_size = static_cast<uint64_t>(st.st_size);
    if (file_size < SSTableWriter::kFooterSize) {
        ::close(fd);
        return Status::Corruption("SSTable too small for footer: " + path);
    }

    auto reader = std::shared_ptr<SSTableReader>(new SSTableReader());
    reader->fd_ = fd;
    reader->meta_.table_id = table_id;
    reader->meta_.path = path;
    reader->meta_.file_size = file_size;
    reader->buffer_pool_ = buffer_pool;
    reader->metrics_ = metrics;

    uint8_t footer[SSTableWriter::kFooterSize];
    Status read_st = reader->pread_exact(
        file_size - SSTableWriter::kFooterSize, footer, SSTableWriter::kFooterSize);
    if (!read_st.ok()) {
        return read_st;
    }

    uint32_t magic = decode_u32(footer + 56);
    uint32_t stored_crc = decode_u32(footer + 60);
    uint32_t computed_crc = crc32(footer, 60);
    if (magic != SSTableWriter::kFooterMagic || stored_crc != computed_crc) {
        return Status::Corruption("SSTable footer magic/CRC mismatch: " + path);
    }

    uint64_t index_offset = decode_u64(footer + 0);
    uint64_t index_size = decode_u64(footer + 8);
    uint64_t bloom_offset = decode_u64(footer + 16);
    uint64_t bloom_size = decode_u64(footer + 24);
    reader->meta_.entry_count = decode_u64(footer + 32);
    reader->meta_.min_ts = decode_u64(footer + 40);
    reader->meta_.max_ts = decode_u64(footer + 48);

    if (index_offset + index_size > file_size - SSTableWriter::kFooterSize ||
        bloom_offset + bloom_size > file_size - SSTableWriter::kFooterSize) {
        return Status::Corruption("SSTable section bounds invalid: " + path);
    }

    // Load sparse index
    std::vector<uint8_t> index_buf(static_cast<size_t>(index_size));
    read_st = reader->pread_exact(index_offset, index_buf.data(), index_buf.size());
    if (!read_st.ok()) {
        return read_st;
    }
    if (index_buf.size() < 4) {
        return Status::Corruption("SSTable sparse index truncated: " + path);
    }
    uint32_t num_blocks = decode_u32(index_buf.data());
    size_t pos = 4;
    reader->sparse_index_.reserve(num_blocks);
    for (uint32_t i = 0; i < num_blocks; ++i) {
        if (pos + 4 > index_buf.size()) {
            return Status::Corruption("SSTable sparse index entry truncated");
        }
        uint32_t klen = decode_u32(index_buf.data() + pos);
        pos += 4;
        if (pos + klen + 12 > index_buf.size()) {
            return Status::Corruption("SSTable sparse index key truncated");
        }
        SparseIndexEntry entry;
        entry.first_key.assign(reinterpret_cast<const char*>(index_buf.data() + pos), klen);
        pos += klen;
        entry.block_offset = decode_u64(index_buf.data() + pos);
        pos += 8;
        entry.block_size = decode_u32(index_buf.data() + pos);
        pos += 4;
        reader->sparse_index_.push_back(std::move(entry));
    }

    // Load Bloom filter
    std::vector<uint8_t> bloom_buf(static_cast<size_t>(bloom_size));
    read_st = reader->pread_exact(bloom_offset, bloom_buf.data(), bloom_buf.size());
    if (!read_st.ok()) {
        return read_st;
    }
    auto bf = BloomFilter::deserialize(bloom_buf.data(), bloom_buf.size());
    if (!bf.has_value()) {
        return Status::Corruption("SSTable Bloom filter corrupted: " + path);
    }
    reader->bloom_filter_ = std::move(*bf);

    return reader;
}

Result<BlockBuffer> SSTableReader::load_block(size_t block_idx, bool use_cache) const {
    const auto& entry = sparse_index_[block_idx];
    if (use_cache && buffer_pool_) {
        BlockBuffer cached = buffer_pool_->get(meta_.table_id, entry.block_offset);
        if (cached) {
            return cached;
        }
    }
    auto buf = std::make_shared<std::vector<uint8_t>>(entry.block_size);
    Status st = pread_exact(entry.block_offset, buf->data(), entry.block_size);
    if (!st.ok()) {
        return st;
    }
    BlockBuffer cbuf = std::move(buf);
    if (use_cache && buffer_pool_) {
        buffer_pool_->put(meta_.table_id, entry.block_offset, cbuf);
    }
    return cbuf;
}

Result<std::vector<Record>> SSTableReader::decode_block(const uint8_t* data, size_t len) {
    std::vector<Record> records;
    size_t pos = 0;
    while (pos < len) {
        if (pos + 17 > len) {
            return Status::Corruption("SSTable block record header truncated");
        }
        uint32_t klen = decode_u32(data + pos);
        uint32_t vlen = decode_u32(data + pos + 4);
        bool tombstone = data[pos + 8] != 0;
        Timestamp ts = decode_u64(data + pos + 9);
        pos += 17;
        if (pos + klen + vlen > len) {
            return Status::Corruption("SSTable block record payload truncated");
        }
        Record rec;
        rec.key.assign(reinterpret_cast<const char*>(data + pos), klen);
        pos += klen;
        rec.value.assign(reinterpret_cast<const char*>(data + pos), vlen);
        pos += vlen;
        rec.tombstone = tombstone;
        rec.timestamp = ts;
        records.push_back(std::move(rec));
    }
    return records;
}

Result<std::optional<Record>> SSTableReader::get(const Key& key) const {
    if (sparse_index_.empty()) {
        return std::optional<Record>{std::nullopt};
    }
    if (!bloom_filter_.might_contain(key)) {
        if (metrics_) {
            metrics_->inc_bloom_rejections();
        }
        return std::optional<Record>{std::nullopt};
    }

    // Find last block whose first_key <= key
    auto it = std::upper_bound(
        sparse_index_.begin(),
        sparse_index_.end(),
        key,
        [](const Key& k, const SparseIndexEntry& e) { return k < e.first_key; });
    if (it == sparse_index_.begin()) {
        return std::optional<Record>{std::nullopt};
    }
    size_t block_idx = static_cast<size_t>((it - sparse_index_.begin()) - 1);

    auto block_res = load_block(block_idx);
    if (!block_res.ok()) {
        return block_res.status();
    }
    auto recs_res = decode_block(block_res.value()->data(), block_res.value()->size());
    if (!recs_res.ok()) {
        return recs_res.status();
    }
    for (auto& rec : recs_res.value()) {
        if (rec.key == key) {
            return std::optional<Record>{std::move(rec)};
        }
        if (rec.key > key) {
            break;
        }
    }
    return std::optional<Record>{std::nullopt};
}

Result<std::vector<Record>> SSTableReader::read_all(bool use_cache) const {
    std::vector<Record> all;
    all.reserve(static_cast<size_t>(meta_.entry_count));
    for (size_t i = 0; i < sparse_index_.size(); ++i) {
        auto block_res = load_block(i, use_cache);
        if (!block_res.ok()) {
            return block_res.status();
        }
        auto recs_res = decode_block(block_res.value()->data(), block_res.value()->size());
        if (!recs_res.ok()) {
            return recs_res.status();
        }
        for (auto& rec : recs_res.value()) {
            all.push_back(std::move(rec));
        }
    }
    return all;
}

Result<std::vector<Record>> SSTableReader::scan_prefix(const std::string& prefix) const {
    std::vector<Record> out;
    if (sparse_index_.empty()) {
        return out;
    }

    size_t start_block = 0;
    if (!prefix.empty()) {
        auto it = std::upper_bound(
            sparse_index_.begin(),
            sparse_index_.end(),
            prefix,
            [](const Key& k, const SparseIndexEntry& e) { return k < e.first_key; });
        start_block = (it == sparse_index_.begin())
                          ? 0
                          : static_cast<size_t>((it - sparse_index_.begin()) - 1);
    }

    for (size_t i = start_block; i < sparse_index_.size(); ++i) {
        if (!prefix.empty() &&
            sparse_index_[i].first_key.compare(0, prefix.size(), prefix) > 0) {
            break;
        }
        auto block_res = load_block(i);
        if (!block_res.ok()) {
            return block_res.status();
        }
        auto recs_res = decode_block(block_res.value()->data(), block_res.value()->size());
        if (!recs_res.ok()) {
            return recs_res.status();
        }
        for (auto& rec : recs_res.value()) {
            if (!prefix.empty()) {
                int cmp = rec.key.compare(0, prefix.size(), prefix);
                if (cmp < 0) {
                    continue;
                }
                if (cmp > 0) {
                    return out;
                }
            }
            out.push_back(std::move(rec));
        }
    }
    return out;
}

Result<std::vector<Record>> SSTableReader::range_query(
    const Key& start_key, const Key& end_key) const {
    std::vector<Record> out;
    if (sparse_index_.empty() || end_key < start_key) {
        return out;
    }
    auto it = std::upper_bound(
        sparse_index_.begin(),
        sparse_index_.end(),
        start_key,
        [](const Key& k, const SparseIndexEntry& e) { return k < e.first_key; });
    size_t start_block = (it == sparse_index_.begin())
                             ? 0
                             : static_cast<size_t>((it - sparse_index_.begin()) - 1);

    for (size_t i = start_block; i < sparse_index_.size(); ++i) {
        if (sparse_index_[i].first_key > end_key) {
            break;
        }
        auto block_res = load_block(i);
        if (!block_res.ok()) {
            return block_res.status();
        }
        auto recs_res = decode_block(block_res.value()->data(), block_res.value()->size());
        if (!recs_res.ok()) {
            return recs_res.status();
        }
        for (auto& rec : recs_res.value()) {
            if (rec.key < start_key) {
                continue;
            }
            if (rec.key > end_key) {
                return out;
            }
            out.push_back(std::move(rec));
        }
    }
    return out;
}

}  // namespace atlas
