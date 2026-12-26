#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <string_view>
#include <vector>

namespace atlas {

// Space-efficient probabilistic set membership filter using Kirsch-Mitzenmacher double hashing.
class BloomFilter {
public:
    BloomFilter(size_t expected_items = 1024, double false_positive_rate = 0.01) {
        if (expected_items == 0) {
            expected_items = 16;
        }
        false_positive_rate = std::clamp(false_positive_rate, 1e-6, 0.5);

        const double ln2 = std::log(2.0);
        double m = -static_cast<double>(expected_items) * std::log(false_positive_rate) / (ln2 * ln2);
        bit_count_ = std::max<size_t>(64, static_cast<size_t>(std::ceil(m)));
        double k = (static_cast<double>(bit_count_) / static_cast<double>(expected_items)) * ln2;
        hash_count_ = std::clamp<uint32_t>(static_cast<uint32_t>(std::round(k)), 1U, 16U);
        bits_.assign((bit_count_ + 7) / 8, 0);
    }

    void add(std::string_view key) {
        const auto [h1, h2] = hash_pair(key);
        for (uint32_t i = 0; i < hash_count_; ++i) {
            size_t bit = static_cast<size_t>((h1 + static_cast<uint64_t>(i) * h2) % bit_count_);
            bits_[bit >> 3U] |= static_cast<uint8_t>(1U << (bit & 7U));
        }
    }

    bool might_contain(std::string_view key) const {
        if (bit_count_ == 0 || bits_.empty()) {
            return false;
        }
        const auto [h1, h2] = hash_pair(key);
        for (uint32_t i = 0; i < hash_count_; ++i) {
            size_t bit = static_cast<size_t>((h1 + static_cast<uint64_t>(i) * h2) % bit_count_);
            if ((bits_[bit >> 3U] & static_cast<uint8_t>(1U << (bit & 7U))) == 0) {
                return false;
            }
        }
        return true;
    }

    size_t bit_count() const noexcept { return bit_count_; }
    uint32_t hash_count() const noexcept { return hash_count_; }
    size_t byte_size() const noexcept { return bits_.size(); }

    // Binary format: [bit_count: 8B LE][hash_count: 4B LE][raw bitset bytes]
    std::vector<uint8_t> serialize() const {
        std::vector<uint8_t> out(12 + bits_.size());
        uint64_t bc = static_cast<uint64_t>(bit_count_);
        uint32_t hc = hash_count_;
        std::memcpy(out.data(), &bc, 8);
        std::memcpy(out.data() + 8, &hc, 4);
        if (!bits_.empty()) {
            std::copy(bits_.begin(), bits_.end(), out.begin() + 12);
        }
        return out;
    }

    static std::optional<BloomFilter> deserialize(const uint8_t* data, size_t len) {
        if (len < 12) {
            return std::nullopt;
        }
        uint64_t bc = 0;
        uint32_t hc = 0;
        std::memcpy(&bc, data, 8);
        std::memcpy(&hc, data + 8, 4);
        if (bc == 0 || hc == 0 || hc > 32) {
            return std::nullopt;
        }
        size_t expected_bytes = static_cast<size_t>((bc + 7) / 8);
        if (len != 12 + expected_bytes) {
            return std::nullopt;
        }
        BloomFilter bf;
        bf.bit_count_ = static_cast<size_t>(bc);
        bf.hash_count_ = hc;
        bf.bits_.assign(data + 12, data + len);
        return bf;
    }

private:
    static uint64_t fnv1a_64(std::string_view sv, uint64_t seed) noexcept {
        uint64_t h = 14695981039346656037ULL ^ seed;
        for (unsigned char c : sv) {
            h ^= static_cast<uint64_t>(c);
            h *= 1099511628211ULL;
        }
        // Final avalanche (Murmur3 fmix64)
        h ^= h >> 33U;
        h *= 0xff51afd7ed558ccdULL;
        h ^= h >> 33U;
        h *= 0xc4ceb9fe1a85ec53ULL;
        h ^= h >> 33U;
        return h;
    }

    static std::pair<uint64_t, uint64_t> hash_pair(std::string_view sv) noexcept {
        uint64_t h1 = fnv1a_64(sv, 0x9e3779b97f4a7c15ULL);
        uint64_t h2 = fnv1a_64(sv, 0xbf58476d1ce4e5b9ULL) | 1ULL;  // odd to avoid degenerate stride
        return {h1, h2};
    }

    size_t bit_count_ = 0;
    uint32_t hash_count_ = 0;
    std::vector<uint8_t> bits_;
};

}  // namespace atlas
