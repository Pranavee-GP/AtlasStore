#pragma once

#include <algorithm>
#include <cstddef>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace atlas {

// In-memory B+ Tree supporting O(log_B N) point lookup, insert, delete with rebalancing,
// and O(log_B N + K) ordered range and prefix scans over linked leaf nodes.
template <typename K, typename V, size_t Order = 32>
class BPlusTree {
    static_assert(Order >= 4, "BPlusTree Order must be at least 4");

public:
    static constexpr size_t kMaxKeys = Order - 1;
    static constexpr size_t kMinLeafKeys = Order / 2;
    static constexpr size_t kMinInternalKeys = (Order - 1) / 2;

    BPlusTree() : root_(std::make_unique<Node>(true)) {}

    // Inserts or updates key. Returns true if inserted new, false if updated existing.
    bool put(const K& key, const V& value) {
        auto split = insert_recursive(root_.get(), key, value);
        if (split.has_value()) {
            auto new_root = std::make_unique<Node>(false);
            new_root->keys.push_back(std::move(split->promoted_key));
            new_root->children.push_back(std::move(root_));
            new_root->children.push_back(std::move(split->right_node));
            root_ = std::move(new_root);
        }
        return last_inserted_new_;
    }

    const V* get(const K& key) const {
        const Node* leaf = find_leaf(key);
        auto it = std::lower_bound(leaf->keys.begin(), leaf->keys.end(), key);
        if (it != leaf->keys.end() && *it == key) {
            size_t idx = static_cast<size_t>(it - leaf->keys.begin());
            return &leaf->values[idx];
        }
        return nullptr;
    }

    V* get(const K& key) {
        Node* leaf = find_leaf(key);
        auto it = std::lower_bound(leaf->keys.begin(), leaf->keys.end(), key);
        if (it != leaf->keys.end() && *it == key) {
            size_t idx = static_cast<size_t>(it - leaf->keys.begin());
            return &leaf->values[idx];
        }
        return nullptr;
    }

    bool contains(const K& key) const {
        return get(key) != nullptr;
    }

    // Erases key and rebalances tree via sibling borrow or merge.
    bool erase(const K& key) {
        bool erased = erase_recursive(root_.get(), key);
        if (erased) {
            --size_;
            if (!root_->is_leaf && root_->keys.empty() && root_->children.size() == 1) {
                root_ = std::move(root_->children[0]);
            }
        }
        return erased;
    }

    // Inclusive range query [start_key, end_key].
    std::vector<std::pair<K, V>> range_query(
        const K& start_key,
        const K& end_key,
        size_t limit = std::numeric_limits<size_t>::max()) const {
        std::vector<std::pair<K, V>> result;
        if (end_key < start_key || limit == 0 || size_ == 0) {
            return result;
        }
        const Node* leaf = find_leaf(start_key);
        auto it = std::lower_bound(leaf->keys.begin(), leaf->keys.end(), start_key);
        size_t idx = static_cast<size_t>(it - leaf->keys.begin());
        while (leaf != nullptr && result.size() < limit) {
            while (idx < leaf->keys.size() && result.size() < limit) {
                if (end_key < leaf->keys[idx]) {
                    return result;
                }
                result.emplace_back(leaf->keys[idx], leaf->values[idx]);
                ++idx;
            }
            leaf = leaf->next;
            idx = 0;
        }
        return result;
    }

    // Prefix scan for std::string keys.
    std::vector<std::pair<K, V>> scan_prefix(
        const std::string& prefix,
        size_t limit = std::numeric_limits<size_t>::max()) const
        requires std::is_same_v<K, std::string>
    {
        std::vector<std::pair<K, V>> result;
        if (limit == 0 || size_ == 0) {
            return result;
        }
        const Node* leaf = find_leaf(prefix);
        auto it = std::lower_bound(leaf->keys.begin(), leaf->keys.end(), prefix);
        size_t idx = static_cast<size_t>(it - leaf->keys.begin());
        while (leaf != nullptr && result.size() < limit) {
            while (idx < leaf->keys.size() && result.size() < limit) {
                const std::string& k = leaf->keys[idx];
                if (!prefix.empty() &&
                    (k.size() < prefix.size() || k.compare(0, prefix.size(), prefix) != 0)) {
                    return result;
                }
                result.emplace_back(k, leaf->values[idx]);
                ++idx;
            }
            leaf = leaf->next;
            idx = 0;
        }
        return result;
    }

    template <typename Fn>
    void for_each(Fn&& fn) const {
        const Node* curr = root_.get();
        while (!curr->is_leaf) {
            curr = curr->children.front().get();
        }
        while (curr != nullptr) {
            for (size_t i = 0; i < curr->keys.size(); ++i) {
                fn(curr->keys[i], curr->values[i]);
            }
            curr = curr->next;
        }
    }

    void clear() {
        root_ = std::make_unique<Node>(true);
        size_ = 0;
    }

    size_t size() const noexcept { return size_; }
    bool empty() const noexcept { return size_ == 0; }

    size_t height() const noexcept {
        size_t h = 1;
        const Node* curr = root_.get();
        while (!curr->is_leaf) {
            curr = curr->children.front().get();
            ++h;
        }
        return h;
    }

    // Structural invariant checker used in unit tests.
    bool validate_invariants() const {
        if (!root_) {
            return false;
        }
        int leaf_depth = -1;
        size_t counted = 0;
        if (!validate_node(root_.get(), true, 0, nullptr, nullptr, leaf_depth, counted)) {
            return false;
        }
        if (counted != size_) {
            return false;
        }
        // Verify doubly-linked leaf chain matches total count and strict ascending order.
        const Node* leaf = root_.get();
        while (!leaf->is_leaf) {
            leaf = leaf->children.front().get();
        }
        if (leaf->prev != nullptr) {
            return false;
        }
        size_t chain_count = 0;
        const K* prev_key = nullptr;
        while (leaf != nullptr) {
            for (const auto& k : leaf->keys) {
                if (prev_key && !(*prev_key < k)) {
                    return false;
                }
                prev_key = &k;
                ++chain_count;
            }
            if (leaf->next && leaf->next->prev != leaf) {
                return false;
            }
            leaf = leaf->next;
        }
        return chain_count == size_;
    }

private:
    struct Node {
        bool is_leaf;
        std::vector<K> keys;
        std::vector<V> values;                     // used when is_leaf == true
        std::vector<std::unique_ptr<Node>> children;  // used when is_leaf == false
        Node* next = nullptr;                      // non-owning sibling links (leaves only)
        Node* prev = nullptr;

        explicit Node(bool leaf) : is_leaf(leaf) {}
    };

    struct SplitResult {
        K promoted_key;
        std::unique_ptr<Node> right_node;
    };

    const Node* find_leaf(const K& key) const {
        const Node* curr = root_.get();
        while (!curr->is_leaf) {
            auto it = std::upper_bound(curr->keys.begin(), curr->keys.end(), key);
            size_t idx = static_cast<size_t>(it - curr->keys.begin());
            curr = curr->children[idx].get();
        }
        return curr;
    }

    Node* find_leaf(const K& key) {
        Node* curr = root_.get();
        while (!curr->is_leaf) {
            auto it = std::upper_bound(curr->keys.begin(), curr->keys.end(), key);
            size_t idx = static_cast<size_t>(it - curr->keys.begin());
            curr = curr->children[idx].get();
        }
        return curr;
    }

    std::optional<SplitResult> insert_recursive(Node* node, const K& key, const V& value) {
        if (node->is_leaf) {
            auto it = std::lower_bound(node->keys.begin(), node->keys.end(), key);
            size_t idx = static_cast<size_t>(it - node->keys.begin());
            if (it != node->keys.end() && *it == key) {
                node->values[idx] = value;
                last_inserted_new_ = false;
                return std::nullopt;
            }
            node->keys.insert(it, key);
            node->values.insert(node->values.begin() + static_cast<ptrdiff_t>(idx), value);
            ++size_;
            last_inserted_new_ = true;

            if (node->keys.size() <= kMaxKeys) {
                return std::nullopt;
            }
            // Split leaf
            size_t mid = node->keys.size() / 2;
            auto right = std::make_unique<Node>(true);
            right->keys.assign(
                std::make_move_iterator(node->keys.begin() + static_cast<ptrdiff_t>(mid)),
                std::make_move_iterator(node->keys.end()));
            right->values.assign(
                std::make_move_iterator(node->values.begin() + static_cast<ptrdiff_t>(mid)),
                std::make_move_iterator(node->values.end()));
            node->keys.resize(mid);
            node->values.resize(mid);

            right->next = node->next;
            right->prev = node;
            if (node->next) {
                node->next->prev = right.get();
            }
            node->next = right.get();

            K promoted = right->keys.front();
            return SplitResult{std::move(promoted), std::move(right)};
        }

        // Internal node
        auto it = std::upper_bound(node->keys.begin(), node->keys.end(), key);
        size_t child_idx = static_cast<size_t>(it - node->keys.begin());
        auto child_split = insert_recursive(node->children[child_idx].get(), key, value);
        if (!child_split.has_value()) {
            return std::nullopt;
        }

        node->keys.insert(
            node->keys.begin() + static_cast<ptrdiff_t>(child_idx),
            std::move(child_split->promoted_key));
        node->children.insert(
            node->children.begin() + static_cast<ptrdiff_t>(child_idx + 1),
            std::move(child_split->right_node));

        if (node->keys.size() <= kMaxKeys) {
            return std::nullopt;
        }

        // Split internal node
        size_t mid = node->keys.size() / 2;
        K promoted = std::move(node->keys[mid]);
        auto right = std::make_unique<Node>(false);
        right->keys.assign(
            std::make_move_iterator(node->keys.begin() + static_cast<ptrdiff_t>(mid + 1)),
            std::make_move_iterator(node->keys.end()));
        right->children.assign(
            std::make_move_iterator(node->children.begin() + static_cast<ptrdiff_t>(mid + 1)),
            std::make_move_iterator(node->children.end()));
        node->keys.resize(mid);
        node->children.resize(mid + 1);

        return SplitResult{std::move(promoted), std::move(right)};
    }

    bool erase_recursive(Node* node, const K& key) {
        if (node->is_leaf) {
            auto it = std::lower_bound(node->keys.begin(), node->keys.end(), key);
            if (it == node->keys.end() || *it != key) {
                return false;
            }
            size_t idx = static_cast<size_t>(it - node->keys.begin());
            node->keys.erase(it);
            node->values.erase(node->values.begin() + static_cast<ptrdiff_t>(idx));
            return true;
        }

        auto it = std::upper_bound(node->keys.begin(), node->keys.end(), key);
        size_t child_idx = static_cast<size_t>(it - node->keys.begin());
        Node* child = node->children[child_idx].get();

        if (!erase_recursive(child, key)) {
            return false;
        }

        const size_t min_keys = child->is_leaf ? kMinLeafKeys : kMinInternalKeys;
        if (child->keys.size() < min_keys) {
            rebalance_child(node, child_idx);
        }
        return true;
    }

    void rebalance_child(Node* parent, size_t idx) {
        Node* child = parent->children[idx].get();
        if (child->is_leaf) {
            // Try borrowing from left sibling
            if (idx > 0) {
                Node* left = parent->children[idx - 1].get();
                if (left->keys.size() > kMinLeafKeys) {
                    child->keys.insert(child->keys.begin(), std::move(left->keys.back()));
                    child->values.insert(child->values.begin(), std::move(left->values.back()));
                    left->keys.pop_back();
                    left->values.pop_back();
                    parent->keys[idx - 1] = child->keys.front();
                    return;
                }
            }
            // Try borrowing from right sibling
            if (idx + 1 < parent->children.size()) {
                Node* right = parent->children[idx + 1].get();
                if (right->keys.size() > kMinLeafKeys) {
                    child->keys.push_back(std::move(right->keys.front()));
                    child->values.push_back(std::move(right->values.front()));
                    right->keys.erase(right->keys.begin());
                    right->values.erase(right->values.begin());
                    parent->keys[idx] = right->keys.front();
                    return;
                }
            }
            // Merge leaves
            if (idx > 0) {
                merge_leaves(parent, idx - 1);
            } else {
                merge_leaves(parent, idx);
            }
        } else {
            // Internal node rebalance: borrow from left sibling
            if (idx > 0) {
                Node* left = parent->children[idx - 1].get();
                if (left->keys.size() > kMinInternalKeys) {
                    child->keys.insert(child->keys.begin(), std::move(parent->keys[idx - 1]));
                    parent->keys[idx - 1] = std::move(left->keys.back());
                    left->keys.pop_back();
                    child->children.insert(
                        child->children.begin(), std::move(left->children.back()));
                    left->children.pop_back();
                    return;
                }
            }
            // Borrow from right sibling
            if (idx + 1 < parent->children.size()) {
                Node* right = parent->children[idx + 1].get();
                if (right->keys.size() > kMinInternalKeys) {
                    child->keys.push_back(std::move(parent->keys[idx]));
                    parent->keys[idx] = std::move(right->keys.front());
                    right->keys.erase(right->keys.begin());
                    child->children.push_back(std::move(right->children.front()));
                    right->children.erase(right->children.begin());
                    return;
                }
            }
            // Merge internal nodes
            if (idx > 0) {
                merge_internals(parent, idx - 1);
            } else {
                merge_internals(parent, idx);
            }
        }
    }

    void merge_leaves(Node* parent, size_t left_idx) {
        Node* left = parent->children[left_idx].get();
        Node* right = parent->children[left_idx + 1].get();

        left->keys.insert(
            left->keys.end(),
            std::make_move_iterator(right->keys.begin()),
            std::make_move_iterator(right->keys.end()));
        left->values.insert(
            left->values.end(),
            std::make_move_iterator(right->values.begin()),
            std::make_move_iterator(right->values.end()));

        left->next = right->next;
        if (right->next) {
            right->next->prev = left;
        }

        parent->keys.erase(parent->keys.begin() + static_cast<ptrdiff_t>(left_idx));
        parent->children.erase(parent->children.begin() + static_cast<ptrdiff_t>(left_idx + 1));
    }

    void merge_internals(Node* parent, size_t left_idx) {
        Node* left = parent->children[left_idx].get();
        Node* right = parent->children[left_idx + 1].get();

        left->keys.push_back(std::move(parent->keys[left_idx]));
        left->keys.insert(
            left->keys.end(),
            std::make_move_iterator(right->keys.begin()),
            std::make_move_iterator(right->keys.end()));
        left->children.insert(
            left->children.end(),
            std::make_move_iterator(right->children.begin()),
            std::make_move_iterator(right->children.end()));

        parent->keys.erase(parent->keys.begin() + static_cast<ptrdiff_t>(left_idx));
        parent->children.erase(parent->children.begin() + static_cast<ptrdiff_t>(left_idx + 1));
    }

    bool validate_node(
        const Node* node,
        bool is_root,
        int depth,
        const K* min_bound,
        const K* max_bound,
        int& leaf_depth,
        size_t& counted) const {
        if (node->keys.size() > kMaxKeys) {
            return false;
        }
        for (size_t i = 1; i < node->keys.size(); ++i) {
            if (!(node->keys[i - 1] < node->keys[i])) {
                return false;
            }
        }
        for (const auto& k : node->keys) {
            if (min_bound && k < *min_bound) {
                return false;
            }
            if (max_bound && !(k < *max_bound)) {
                return false;
            }
        }
        if (node->is_leaf) {
            if (!is_root && node->keys.size() < kMinLeafKeys) {
                return false;
            }
            if (node->keys.size() != node->values.size()) {
                return false;
            }
            if (leaf_depth == -1) {
                leaf_depth = depth;
            } else if (leaf_depth != depth) {
                return false;
            }
            counted += node->keys.size();
            return true;
        }
        if (!is_root && node->keys.size() < kMinInternalKeys) {
            return false;
        }
        if (node->children.size() != node->keys.size() + 1) {
            return false;
        }
        for (size_t i = 0; i < node->children.size(); ++i) {
            const K* child_min = (i == 0) ? min_bound : &node->keys[i - 1];
            const K* child_max = (i == node->keys.size()) ? max_bound : &node->keys[i];
            if (!validate_node(
                    node->children[i].get(),
                    false,
                    depth + 1,
                    child_min,
                    child_max,
                    leaf_depth,
                    counted)) {
                return false;
            }
        }
        return true;
    }

    std::unique_ptr<Node> root_;
    size_t size_ = 0;
    bool last_inserted_new_ = false;
};

}  // namespace atlas
