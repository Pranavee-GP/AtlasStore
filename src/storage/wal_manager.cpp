#include "atlas/storage/wal_manager.hpp"
#include "atlas/common/crc32.hpp"

#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

namespace atlas {

namespace {

std::string errno_msg(const std::string& prefix, int err) {
    return prefix + ": " + std::strerror(err);
}

void write_u32_le(uint8_t* dst, uint32_t v) {
    dst[0] = static_cast<uint8_t>(v & 0xFFU);
    dst[1] = static_cast<uint8_t>((v >> 8U) & 0xFFU);
    dst[2] = static_cast<uint8_t>((v >> 16U) & 0xFFU);
    dst[3] = static_cast<uint8_t>((v >> 24U) & 0xFFU);
}

void write_u64_le(uint8_t* dst, uint64_t v) {
    for (int i = 0; i < 8; ++i) {
        dst[i] = static_cast<uint8_t>((v >> (8 * i)) & 0xFFU);
    }
}

uint32_t read_u32_le(const uint8_t* src) {
    return static_cast<uint32_t>(src[0]) |
           (static_cast<uint32_t>(src[1]) << 8U) |
           (static_cast<uint32_t>(src[2]) << 16U) |
           (static_cast<uint32_t>(src[3]) << 24U);
}

uint64_t read_u64_le(const uint8_t* src) {
    uint64_t v = 0;
    for (int i = 0; i < 8; ++i) {
        v |= (static_cast<uint64_t>(src[i]) << (8 * i));
    }
    return v;
}

}  // namespace

WALManager::WALManager(
    std::string wal_path,
    SyncPolicy sync_policy,
    size_t batch_sync_ops,
    MetricsCollector* metrics)
    : path_(std::move(wal_path)),
      sync_policy_(sync_policy),
      batch_sync_ops_(batch_sync_ops == 0 ? 1 : batch_sync_ops),
      metrics_(metrics) {}

WALManager::~WALManager() {
    close();
}

Status WALManager::open() {
    std::lock_guard<std::mutex> lock(mu_);
    if (fd_ >= 0) {
        return Status::Ok();
    }
    fd_ = ::open(path_.c_str(), O_RDWR | O_CREAT, 0644);
    if (fd_ < 0) {
        return Status::IoError(errno_msg("failed to open WAL " + path_, errno));
    }
    return Status::Ok();
}

void WALManager::close() {
    std::lock_guard<std::mutex> lock(mu_);
    if (fd_ >= 0) {
        if (sync_policy_ != SyncPolicy::NONE) {
            (void)::fsync(fd_);
        }
        ::close(fd_);
        fd_ = -1;
    }
}

Result<WalRecoveryStats> WALManager::replay(
    const std::function<void(const WalRecord&)>& on_record) {
    std::lock_guard<std::mutex> lock(mu_);
    if (fd_ < 0) {
        return Status::IoError("WAL not open");
    }

    struct stat st{};
    if (::fstat(fd_, &st) != 0) {
        return Status::IoError(errno_msg("fstat WAL failed", errno));
    }
    const uint64_t file_size = static_cast<uint64_t>(st.st_size);
    if (::lseek(fd_, 0, SEEK_SET) < 0) {
        return Status::IoError(errno_msg("lseek WAL failed", errno));
    }

    WalRecoveryStats stats;
    uint64_t offset = 0;
    std::vector<uint8_t> payload;
    constexpr uint32_t kMaxPayloadLimit = 16U * 1024U * 1024U;

    while (offset < file_size) {
        if (file_size - offset < kHeaderSize) {
            stats.had_corrupt_tail = true;
            break;
        }
        uint8_t header[kHeaderSize];
        ssize_t n = ::pread(fd_, header, kHeaderSize, static_cast<off_t>(offset));
        if (n != static_cast<ssize_t>(kHeaderSize)) {
            stats.had_corrupt_tail = true;
            break;
        }

        uint32_t magic = read_u32_le(header);
        uint32_t stored_crc = read_u32_le(header + 4);
        Lsn lsn = read_u64_le(header + 8);
        uint8_t op_byte = header[16];
        Timestamp ts = read_u64_le(header + 17);
        uint32_t key_len = read_u32_le(header + 25);
        uint32_t val_len = read_u32_le(header + 29);

        if (magic != kWalMagic ||
            (op_byte != static_cast<uint8_t>(WalOp::PUT) &&
             op_byte != static_cast<uint8_t>(WalOp::DELETE)) ||
            key_len == 0 ||
            key_len > kMaxPayloadLimit ||
            val_len > kMaxPayloadLimit) {
            stats.had_corrupt_tail = true;
            break;
        }

        uint64_t record_size = kHeaderSize + static_cast<uint64_t>(key_len) + static_cast<uint64_t>(val_len);
        if (record_size > file_size - offset) {
            stats.had_corrupt_tail = true;
            break;
        }

        payload.resize(static_cast<size_t>(key_len) + static_cast<size_t>(val_len));
        size_t total_read = 0;
        while (total_read < payload.size()) {
            ssize_t r = ::pread(
                fd_,
                payload.data() + total_read,
                payload.size() - total_read,
                static_cast<off_t>(offset + kHeaderSize + total_read));
            if (r <= 0) {
                if (r < 0 && errno == EINTR) {
                    continue;
                }
                stats.had_corrupt_tail = true;
                break;
            }
            total_read += static_cast<size_t>(r);
        }
        if (stats.had_corrupt_tail) {
            break;
        }

        // Verify CRC32 over header[8..33) + payload
        uint32_t computed_crc = crc32(header + 8, kHeaderSize - 8);
        computed_crc = crc32(payload.data(), payload.size(), computed_crc);
        if (computed_crc != stored_crc) {
            stats.had_corrupt_tail = true;
            break;
        }

        WalRecord rec;
        rec.lsn = lsn;
        rec.op = static_cast<WalOp>(op_byte);
        rec.timestamp = ts;
        rec.key.assign(reinterpret_cast<const char*>(payload.data()), key_len);
        rec.value.assign(reinterpret_cast<const char*>(payload.data() + key_len), val_len);

        if (on_record) {
            on_record(rec);
        }

        offset += record_size;
        ++stats.valid_records;
        stats.last_lsn = lsn;
        if (lsn >= next_lsn_) {
            next_lsn_ = lsn + 1;
        }
    }

    if (stats.had_corrupt_tail && offset < file_size) {
        stats.truncated_bytes = static_cast<size_t>(file_size - offset);
        if (::ftruncate(fd_, static_cast<off_t>(offset)) != 0) {
            return Status::IoError(errno_msg("ftruncate corrupt WAL tail failed", errno));
        }
        auto sync_st = fsync_locked();
        if (!sync_st.ok()) {
            return sync_st;
        }
    }

    if (::lseek(fd_, static_cast<off_t>(offset), SEEK_SET) < 0) {
        return Status::IoError(errno_msg("lseek WAL end failed", errno));
    }
    return stats;
}

Result<Lsn> WALManager::append(WalOp op, const Key& key, const Value& value, Timestamp ts) {
    std::lock_guard<std::mutex> lock(mu_);
    if (fd_ < 0) {
        return Status::IoError("WAL not open");
    }

    const Lsn lsn = next_lsn_;
    const size_t total_len = kHeaderSize + key.size() + value.size();
    std::vector<uint8_t> buf(total_len);

    write_u32_le(buf.data(), kWalMagic);
    write_u64_le(buf.data() + 8, lsn);
    buf[16] = static_cast<uint8_t>(op);
    write_u64_le(buf.data() + 17, ts);
    write_u32_le(buf.data() + 25, static_cast<uint32_t>(key.size()));
    write_u32_le(buf.data() + 29, static_cast<uint32_t>(value.size()));

    if (!key.empty()) {
        std::memcpy(buf.data() + kHeaderSize, key.data(), key.size());
    }
    if (!value.empty()) {
        std::memcpy(buf.data() + kHeaderSize + key.size(), value.data(), value.size());
    }

    uint32_t checksum = crc32(buf.data() + 8, total_len - 8);
    write_u32_le(buf.data() + 4, checksum);

    Status st = write_all(buf.data(), buf.size());
    if (!st.ok()) {
        return st;
    }

    ++next_lsn_;
    ++ops_since_sync_;
    if (metrics_) {
        metrics_->inc_wal_writes();
    }

    if (sync_policy_ == SyncPolicy::ALWAYS ||
        (sync_policy_ == SyncPolicy::BATCH && ops_since_sync_ >= batch_sync_ops_)) {
        st = fsync_locked();
        if (!st.ok()) {
            return st;
        }
    }

    return lsn;
}

Status WALManager::sync() {
    std::lock_guard<std::mutex> lock(mu_);
    if (fd_ < 0) {
        return Status::IoError("WAL not open");
    }
    return fsync_locked();
}

Status WALManager::reset() {
    std::lock_guard<std::mutex> lock(mu_);
    if (fd_ < 0) {
        return Status::IoError("WAL not open");
    }
    if (::ftruncate(fd_, 0) != 0) {
        return Status::IoError(errno_msg("ftruncate WAL reset failed", errno));
    }
    if (::lseek(fd_, 0, SEEK_SET) < 0) {
        return Status::IoError(errno_msg("lseek WAL reset failed", errno));
    }
    return fsync_locked();
}

Lsn WALManager::last_lsn() const {
    std::lock_guard<std::mutex> lock(mu_);
    return next_lsn_ > 1 ? next_lsn_ - 1 : 0;
}

Status WALManager::write_all(const uint8_t* data, size_t len) {
    size_t written = 0;
    while (written < len) {
        ssize_t n = ::write(fd_, data + written, len - written);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            return Status::IoError(errno_msg("WAL write failed", errno));
        }
        written += static_cast<size_t>(n);
    }
    return Status::Ok();
}

Status WALManager::fsync_locked() {
    if (::fsync(fd_) != 0) {
        return Status::IoError(errno_msg("WAL fsync failed", errno));
    }
    ops_since_sync_ = 0;
    if (metrics_) {
        metrics_->inc_wal_syncs();
    }
    return Status::Ok();
}

}  // namespace atlas
