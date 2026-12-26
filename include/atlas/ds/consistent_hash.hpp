#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace atlas {

// 64-bit consistent hashing ring with virtual nodes for balanced partitioning
// and Dynamo-style distinct-physical-node preference lists.
class ConsistentHashRing {
public:
    explicit ConsistentHashRing(size_t virtual_nodes = 64)
        : virtual_nodes_(virtual_nodes == 0 ? 1 : virtual_nodes) {}

    bool add_node(const std::string& node_id) {
        if (node_id.empty() || physical_nodes_.count(node_id) > 0) {
            return false;
        }
        physical_nodes_.insert(node_id);
        for (size_t i = 0; i < virtual_nodes_; ++i) {
            std::string vnode_key = node_id + "#" + std::to_string(i);
            ring_.push_back(RingEntry{hash64(vnode_key), node_id});
        }
        std::sort(ring_.begin(), ring_.end(), [](const RingEntry& a, const RingEntry& b) {
            if (a.token != b.token) {
                return a.token < b.token;
            }
            return a.node_id < b.node_id;
        });
        return true;
    }

    bool remove_node(const std::string& node_id) {
        if (physical_nodes_.erase(node_id) == 0) {
            return false;
        }
        ring_.erase(
            std::remove_if(ring_.begin(), ring_.end(), [&](const RingEntry& e) {
                return e.node_id == node_id;
            }),
            ring_.end());
        return true;
    }

    std::optional<std::string> get_node(std::string_view key) const {
        if (ring_.empty()) {
            return std::nullopt;
        }
        uint64_t token = hash64(key);
        auto it = std::lower_bound(
            ring_.begin(), ring_.end(), token, [](const RingEntry& e, uint64_t t) {
                return e.token < t;
            });
        if (it == ring_.end()) {
            it = ring_.begin();
        }
        return it->node_id;
    }

    // Returns up to replication_factor distinct physical nodes walking clockwise around the ring.
    std::vector<std::string> get_preference_list(
        std::string_view key, size_t replication_factor) const {
        std::vector<std::string> result;
        if (ring_.empty() || replication_factor == 0) {
            return result;
        }
        const size_t target = std::min(replication_factor, physical_nodes_.size());
        result.reserve(target);

        uint64_t token = hash64(key);
        auto it = std::lower_bound(
            ring_.begin(), ring_.end(), token, [](const RingEntry& e, uint64_t t) {
                return e.token < t;
            });
        size_t idx = (it == ring_.end()) ? 0 : static_cast<size_t>(it - ring_.begin());

        for (size_t scanned = 0; scanned < ring_.size() && result.size() < target; ++scanned) {
            const std::string& candidate = ring_[(idx + scanned) % ring_.size()].node_id;
            if (std::find(result.begin(), result.end(), candidate) == result.end()) {
                result.push_back(candidate);
            }
        }
        return result;
    }

    size_t node_count() const noexcept { return physical_nodes_.size(); }
    size_t vnode_count() const noexcept { return ring_.size(); }
    size_t virtual_nodes_per_node() const noexcept { return virtual_nodes_; }

    std::vector<std::string> nodes() const {
        return std::vector<std::string>(physical_nodes_.begin(), physical_nodes_.end());
    }

    static uint64_t hash64(std::string_view sv) noexcept {
        uint64_t h = 14695981039346656037ULL;
        for (unsigned char c : sv) {
            h ^= static_cast<uint64_t>(c);
            h *= 1099511628211ULL;
        }
        h ^= h >> 33U;
        h *= 0xff51afd7ed558ccdULL;
        h ^= h >> 33U;
        h *= 0xc4ceb9fe1a85ec53ULL;
        h ^= h >> 33U;
        return h;
    }

private:
    struct RingEntry {
        uint64_t token;
        std::string node_id;
    };

    size_t virtual_nodes_;
    std::set<std::string> physical_nodes_;
    std::vector<RingEntry> ring_;
};

}  // namespace atlas
