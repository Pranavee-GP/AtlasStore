#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <utility>
#include <vector>

namespace atlas {

// Open-addressing hash map using Robin Hood linear probing and backward-shift deletion.
// Guarantees no tombstone accumulation and O(1) average lookup/insert/erase under uniform hashing.
template <typename K, typename V, typename Hash = std::hash<K>>
class HashMap {
public:
    explicit HashMap(size_t initial_capacity = 16) {
        size_t cap = 16;
        while (cap < initial_capacity) {
            cap <<= 1U;
        }
        slots_.resize(cap);
    }

    // Inserts or updates key. Returns true if a new key was inserted, false if updated.
    bool put(const K& key, const V& value) {
        return emplace_impl(K(key), V(value));
    }

    bool put(K&& key, V&& value) {
        return emplace_impl(std::move(key), std::move(value));
    }

    bool put(const K& key, V&& value) {
        return emplace_impl(K(key), std::move(value));
    }

    V* get(const K& key) {
        size_t idx = find_index(key);
        return idx == kNotFound ? nullptr : &slots_[idx].value;
    }

    const V* get(const K& key) const {
        size_t idx = find_index(key);
        return idx == kNotFound ? nullptr : &slots_[idx].value;
    }

    bool contains(const K& key) const {
        return find_index(key) != kNotFound;
    }

    // Erases key using backward-shift deletion (preserves Robin Hood invariant without tombstones).
    bool erase(const K& key) {
        size_t idx = find_index(key);
        if (idx == kNotFound) {
            return false;
        }
        const size_t mask = slots_.size() - 1;
        size_t curr = idx;
        while (true) {
            size_t next = (curr + 1) & mask;
            if (!slots_[next].occupied || slots_[next].dist == 0) {
                slots_[curr].occupied = false;
                slots_[curr].dist = 0;
                slots_[curr].key = K{};
                slots_[curr].value = V{};
                break;
            }
            slots_[curr] = std::move(slots_[next]);
            --slots_[curr].dist;
            curr = next;
        }
        --size_;
        return true;
    }

    void clear() {
        for (auto& s : slots_) {
            if (s.occupied) {
                s.occupied = false;
                s.dist = 0;
                s.key = K{};
                s.value = V{};
            }
        }
        size_ = 0;
    }

    size_t size() const noexcept { return size_; }
    bool empty() const noexcept { return size_ == 0; }
    size_t capacity() const noexcept { return slots_.size(); }
    double load_factor() const noexcept {
        return slots_.empty() ? 0.0 : static_cast<double>(size_) / static_cast<double>(slots_.size());
    }

    template <typename Fn>
    void for_each(Fn&& fn) const {
        for (const auto& s : slots_) {
            if (s.occupied) {
                fn(s.key, s.value);
            }
        }
    }

    template <typename Fn>
    void for_each(Fn&& fn) {
        for (auto& s : slots_) {
            if (s.occupied) {
                fn(s.key, s.value);
            }
        }
    }

    std::vector<K> keys() const {
        std::vector<K> out;
        out.reserve(size_);
        for (const auto& s : slots_) {
            if (s.occupied) {
                out.push_back(s.key);
            }
        }
        return out;
    }

private:
    static constexpr size_t kNotFound = static_cast<size_t>(-1);

    struct Slot {
        K key{};
        V value{};
        uint32_t dist = 0;
        bool occupied = false;
    };

    static size_t mix_hash(size_t h) noexcept {
        uint64_t x = static_cast<uint64_t>(h);
        x ^= x >> 33U;
        x *= 0xff51afd7ed558ccdULL;
        x ^= x >> 33U;
        x *= 0xc4ceb9fe1a85ec53ULL;
        x ^= x >> 33U;
        return static_cast<size_t>(x);
    }

    size_t bucket_for(const K& key, size_t mask) const {
        return mix_hash(hasher_(key)) & mask;
    }

    size_t find_index(const K& key) const {
        if (size_ == 0) {
            return kNotFound;
        }
        const size_t mask = slots_.size() - 1;
        size_t idx = bucket_for(key, mask);
        uint32_t dist = 0;
        while (true) {
            const Slot& s = slots_[idx];
            if (!s.occupied || dist > s.dist) {
                return kNotFound;
            }
            if (s.key == key) {
                return idx;
            }
            idx = (idx + 1) & mask;
            ++dist;
        }
    }

    bool emplace_impl(K&& key, V&& value) {
        if ((size_ + 1) * 4 > slots_.size() * 3) {
            rehash(slots_.size() * 2);
        }
        const size_t mask = slots_.size() - 1;
        size_t idx = bucket_for(key, mask);

        Slot incoming;
        incoming.key = std::move(key);
        incoming.value = std::move(value);
        incoming.dist = 0;
        incoming.occupied = true;

        bool already_swapped = false;
        while (true) {
            Slot& s = slots_[idx];
            if (!s.occupied) {
                s = std::move(incoming);
                ++size_;
                return true;
            }
            if (!already_swapped && s.key == incoming.key) {
                s.value = std::move(incoming.value);
                return false;
            }
            if (s.dist < incoming.dist) {
                std::swap(s, incoming);
                already_swapped = true;
            }
            idx = (idx + 1) & mask;
            ++incoming.dist;
        }
    }

    void rehash(size_t new_capacity) {
        std::vector<Slot> old_slots = std::move(slots_);
        slots_.assign(new_capacity, Slot{});
        size_ = 0;
        for (auto& s : old_slots) {
            if (s.occupied) {
                emplace_impl(std::move(s.key), std::move(s.value));
            }
        }
    }

    std::vector<Slot> slots_;
    size_t size_ = 0;
    Hash hasher_{};
};

}  // namespace atlas
