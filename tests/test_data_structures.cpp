#include "test_framework.hpp"

#include "atlas/common/crc32.hpp"
#include "atlas/ds/bloom_filter.hpp"
#include "atlas/ds/bplus_tree.hpp"
#include "atlas/ds/consistent_hash.hpp"
#include "atlas/ds/hash_map.hpp"
#include "atlas/ds/lru_cache.hpp"
#include "atlas/ds/min_heap.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <random>
#include <string>
#include <unordered_map>
#include <vector>

using namespace atlas;

ATLAS_TEST(Crc32StandardVector) {
    // IEEE 802.3 CRC-32 standard check value for "123456789" is 0xCBF43926
    uint32_t c = crc32("123456789");
    ASSERT_EQ(c, 0xCBF43926U);
    ASSERT_NE(crc32("123456780"), c);
}

ATLAS_TEST(HashMapCrudAndRehash) {
    HashMap<std::string, int> map(16);
    ASSERT_TRUE(map.empty());

    const int N = 5000;
    for (int i = 0; i < N; ++i) {
        bool inserted = map.put("key_" + std::to_string(i), i * 10);
        ASSERT_TRUE(inserted);
    }
    ASSERT_EQ(map.size(), static_cast<size_t>(N));
    ASSERT_TRUE(map.load_factor() <= 0.75);

    // Update existing
    for (int i = 0; i < N; i += 2) {
        bool inserted = map.put("key_" + std::to_string(i), i * 20);
        ASSERT_FALSE(inserted);
    }
    ASSERT_EQ(map.size(), static_cast<size_t>(N));

    // Verify reads
    for (int i = 0; i < N; ++i) {
        int* val = map.get("key_" + std::to_string(i));
        ASSERT_TRUE(val != nullptr);
        ASSERT_EQ(*val, (i % 2 == 0) ? i * 20 : i * 10);
    }

    // Delete odd keys (stress backward-shift deletion)
    for (int i = 1; i < N; i += 2) {
        ASSERT_TRUE(map.erase("key_" + std::to_string(i)));
        ASSERT_FALSE(map.erase("key_" + std::to_string(i)));
    }
    ASSERT_EQ(map.size(), static_cast<size_t>(N / 2));

    for (int i = 0; i < N; ++i) {
        if (i % 2 == 0) {
            int* val = map.get("key_" + std::to_string(i));
            ASSERT_TRUE(val != nullptr);
            ASSERT_EQ(*val, i * 20);
        } else {
            ASSERT_TRUE(map.get("key_" + std::to_string(i)) == nullptr);
        }
    }
}

ATLAS_TEST(HashMapRandomizedAgainstStdMap) {
    HashMap<int, std::string> custom;
    std::unordered_map<int, std::string> ref;
    std::mt19937 rng(42);
    std::uniform_int_distribution<int> key_dist(0, 499);
    std::uniform_int_distribution<int> op_dist(0, 2);

    for (int step = 0; step < 20000; ++step) {
        int k = key_dist(rng);
        int op = op_dist(rng);
        if (op == 0 || op == 1) {
            std::string v = "v" + std::to_string(step);
            bool ins = custom.put(k, v);
            bool ref_ins = ref.find(k) == ref.end();
            ref[k] = v;
            ASSERT_EQ(ins, ref_ins);
        } else {
            bool er = custom.erase(k);
            bool ref_er = ref.erase(k) > 0;
            ASSERT_EQ(er, ref_er);
        }
        ASSERT_EQ(custom.size(), ref.size());
    }

    for (int k = 0; k < 500; ++k) {
        auto* got = custom.get(k);
        auto it = ref.find(k);
        if (it == ref.end()) {
            ASSERT_TRUE(got == nullptr);
        } else {
            ASSERT_TRUE(got != nullptr);
            ASSERT_EQ(*got, it->second);
        }
    }
}

ATLAS_TEST(BPlusTreeSmallOrderStressAndInvariants) {
    // Order=4 forces frequent leaf/internal splits, borrows, and merges.
    BPlusTree<int, std::string, 4> tree;
    std::map<int, std::string> ref;
    std::mt19937 rng(1337);

    std::vector<int> keys;
    for (int i = 0; i < 1000; ++i) {
        keys.push_back(i);
    }
    std::shuffle(keys.begin(), keys.end(), rng);

    for (int k : keys) {
        ASSERT_TRUE(tree.put(k, "val_" + std::to_string(k)));
        ref[k] = "val_" + std::to_string(k);
        if (tree.size() % 50 == 0) {
            ASSERT_TRUE(tree.validate_invariants());
        }
    }
    ASSERT_TRUE(tree.validate_invariants());
    ASSERT_EQ(tree.size(), ref.size());
    ASSERT_TRUE(tree.height() >= 3);

    // Update existing keys
    for (int i = 0; i < 1000; i += 5) {
        ASSERT_FALSE(tree.put(i, "upd_" + std::to_string(i)));
        ref[i] = "upd_" + std::to_string(i);
    }
    ASSERT_TRUE(tree.validate_invariants());

    // Range query check
    auto range = tree.range_query(120, 145);
    ASSERT_EQ(range.size(), 26U);
    for (size_t i = 0; i < range.size(); ++i) {
        int expected_k = 120 + static_cast<int>(i);
        ASSERT_EQ(range[i].first, expected_k);
        ASSERT_EQ(range[i].second, ref[expected_k]);
    }

    // Delete in shuffled order, validating invariants along the way
    std::shuffle(keys.begin(), keys.end(), rng);
    for (size_t i = 0; i < keys.size(); ++i) {
        int k = keys[i];
        ASSERT_TRUE(tree.erase(k));
        ASSERT_FALSE(tree.erase(k));
        ref.erase(k);
        if (i % 40 == 0 || i + 1 == keys.size()) {
            ASSERT_TRUE(tree.validate_invariants());
        }
    }
    ASSERT_TRUE(tree.empty());
    ASSERT_EQ(tree.height(), 1U);
}

ATLAS_TEST(BPlusTreeStringPrefixScan) {
    BPlusTree<std::string, std::string, 8> tree;
    tree.put("user:001", "alice");
    tree.put("user:002", "bob");
    tree.put("user:003", "carol");
    tree.put("order:001", "o1");
    tree.put("order:002", "o2");
    tree.put("item:001", "i1");
    ASSERT_TRUE(tree.validate_invariants());

    auto users = tree.scan_prefix("user:");
    ASSERT_EQ(users.size(), 3U);
    ASSERT_EQ(users[0].first, "user:001");
    ASSERT_EQ(users[2].second, "carol");

    auto limited = tree.scan_prefix("user:", 2);
    ASSERT_EQ(limited.size(), 2U);
    ASSERT_EQ(limited[1].first, "user:002");

    auto empty_res = tree.scan_prefix("missing:");
    ASSERT_TRUE(empty_res.empty());
}

ATLAS_TEST(LruCacheEvictionAndHitRatio) {
    LruCache<std::string, int> cache(3);
    ASSERT_FALSE(cache.put("a", 1).has_value());
    ASSERT_FALSE(cache.put("b", 2).has_value());
    ASSERT_FALSE(cache.put("c", 3).has_value());
    ASSERT_EQ(cache.size(), 3U);

    // Touch "a" so "b" becomes LRU
    auto va = cache.get("a");
    ASSERT_TRUE(va.has_value());
    ASSERT_EQ(*va, 1);

    auto evicted = cache.put("d", 4);
    ASSERT_TRUE(evicted.has_value());
    ASSERT_EQ(evicted->first, "b");
    ASSERT_EQ(evicted->second, 2);
    ASSERT_FALSE(cache.get("b").has_value());
    ASSERT_TRUE(cache.get("c").has_value());
    ASSERT_TRUE(cache.get("d").has_value());
    ASSERT_EQ(cache.hits(), 3U);
    ASSERT_EQ(cache.misses(), 1U);
    ASSERT_EQ(cache.evictions(), 1U);
    ASSERT_TRUE(std::abs(cache.hit_ratio() - 0.75) < 1e-6);
}

ATLAS_TEST(BloomFilterZeroFalseNegativesAndLowFpr) {
    const size_t N = 5000;
    BloomFilter bf(N, 0.01);
    for (size_t i = 0; i < N; ++i) {
        bf.add("present_key_" + std::to_string(i));
    }

    // Zero false negatives guaranteed
    for (size_t i = 0; i < N; ++i) {
        ASSERT_TRUE(bf.might_contain("present_key_" + std::to_string(i)));
    }

    // Measure empirical FPR on disjoint keys
    size_t false_positives = 0;
    const size_t M = 10000;
    for (size_t i = 0; i < M; ++i) {
        if (bf.might_contain("absent_key_" + std::to_string(i))) {
            ++false_positives;
        }
    }
    double fpr = static_cast<double>(false_positives) / static_cast<double>(M);
    ASSERT_TRUE(fpr < 0.03);  // Well within margin of 1% target

    // Serialization round-trip
    auto bytes = bf.serialize();
    auto restored = BloomFilter::deserialize(bytes.data(), bytes.size());
    ASSERT_TRUE(restored.has_value());
    ASSERT_EQ(restored->bit_count(), bf.bit_count());
    ASSERT_EQ(restored->hash_count(), bf.hash_count());
    for (size_t i = 0; i < 500; ++i) {
        ASSERT_TRUE(restored->might_contain("present_key_" + std::to_string(i)));
    }
}

ATLAS_TEST(MinHeapOrdering) {
    MinHeap<int> heap;
    std::vector<int> vals = {42, 7, 19, 1, 99, 3, 7, 15, 0, 50};
    for (int v : vals) {
        heap.push(v);
    }
    std::sort(vals.begin(), vals.end());
    for (int expected : vals) {
        ASSERT_EQ(heap.top(), expected);
        ASSERT_EQ(heap.pop(), expected);
    }
    ASSERT_TRUE(heap.empty());
}

ATLAS_TEST(ConsistentHashRingBalanceAndReassignment) {
    ConsistentHashRing ring(64);
    ASSERT_TRUE(ring.add_node("node1"));
    ASSERT_TRUE(ring.add_node("node2"));
    ASSERT_TRUE(ring.add_node("node3"));
    ASSERT_FALSE(ring.add_node("node1"));  // duplicate rejected

    std::unordered_map<std::string, size_t> counts;
    std::vector<std::string> initial_owner;
    const size_t N = 12000;
    initial_owner.reserve(N);
    for (size_t i = 0; i < N; ++i) {
        std::string key = "record:" + std::to_string(i);
        auto owner = ring.get_node(key);
        ASSERT_TRUE(owner.has_value());
        counts[*owner]++;
        initial_owner.push_back(*owner);

        // Preference list for RF=3 must return 3 distinct nodes
        auto pref = ring.get_preference_list(key, 3);
        ASSERT_EQ(pref.size(), 3U);
        ASSERT_NE(pref[0], pref[1]);
        ASSERT_NE(pref[1], pref[2]);
        ASSERT_NE(pref[0], pref[2]);
    }

    // With 64 vnodes each, each of 3 nodes should hold reasonably close to 1/3 (within 20%..47%)
    for (const auto& [node, count] : counts) {
        double share = static_cast<double>(count) / static_cast<double>(N);
        ASSERT_TRUE(share > 0.20 && share < 0.47);
    }

    // Adding node4 should only move roughly ~1/4 of keys (well under 40%)
    ASSERT_TRUE(ring.add_node("node4"));
    size_t moved = 0;
    for (size_t i = 0; i < N; ++i) {
        auto owner = ring.get_node("record:" + std::to_string(i));
        if (*owner != initial_owner[i]) {
            ++moved;
        }
    }
    double move_ratio = static_cast<double>(moved) / static_cast<double>(N);
    ASSERT_TRUE(move_ratio > 0.10 && move_ratio < 0.40);
}

ATLAS_TEST_MAIN()
