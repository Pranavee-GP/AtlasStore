#pragma once

#include "atlas/ds/hash_map.hpp"

#include <cstddef>
#include <cstdint>
#include <list>
#include <optional>
#include <utility>

namespace atlas {

// O(1) average-time LRU cache backed by a doubly-linked list and atlas::HashMap.
template <typename K, typename V>
class LruCache {
public:
    explicit LruCache(size_t capacity) : capacity_(capacity) {}

    std::optional<V> get(const K& key) {
        auto* it_ptr = index_.get(key);
        if (!it_ptr) {
            ++misses_;
            return std::nullopt;
        }
        ++hits_;
        auto it = *it_ptr;
        items_.splice(items_.begin(), items_, it);
        return it->second;
    }

    // Inserts or updates key. Returns evicted key-value pair if an eviction occurred.
    std::optional<std::pair<K, V>> put(const K& key, V value) {
        if (capacity_ == 0) {
            return std::nullopt;
        }
        auto* it_ptr = index_.get(key);
        if (it_ptr) {
            auto it = *it_ptr;
            it->second = std::move(value);
            items_.splice(items_.begin(), items_, it);
            return std::nullopt;
        }

        std::optional<std::pair<K, V>> evicted;
        if (items_.size() >= capacity_) {
            auto last = std::prev(items_.end());
            evicted = std::move(*last);
            index_.erase(evicted->first);
            items_.pop_back();
            ++evictions_;
        }

        items_.emplace_front(key, std::move(value));
        index_.put(key, items_.begin());
        return evicted;
    }

    bool erase(const K& key) {
        auto* it_ptr = index_.get(key);
        if (!it_ptr) {
            return false;
        }
        items_.erase(*it_ptr);
        index_.erase(key);
        return true;
    }

    bool contains(const K& key) const {
        return index_.contains(key);
    }

    void clear() {
        items_.clear();
        index_.clear();
    }

    size_t size() const noexcept { return items_.size(); }
    size_t capacity() const noexcept { return capacity_; }
    uint64_t hits() const noexcept { return hits_; }
    uint64_t misses() const noexcept { return misses_; }
    uint64_t evictions() const noexcept { return evictions_; }

    double hit_ratio() const noexcept {
        uint64_t total = hits_ + misses_;
        return total == 0 ? 0.0 : static_cast<double>(hits_) / static_cast<double>(total);
    }

private:
    using ListType = std::list<std::pair<K, V>>;
    using ListIter = typename ListType::iterator;

    size_t capacity_;
    ListType items_;
    HashMap<K, ListIter> index_;
    uint64_t hits_ = 0;
    uint64_t misses_ = 0;
    uint64_t evictions_ = 0;
};

}  // namespace atlas
