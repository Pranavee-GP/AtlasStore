#pragma once

#include <cstddef>
#include <functional>
#include <stdexcept>
#include <utility>
#include <vector>

namespace atlas {

// Binary min-heap priority queue used for k-way merge during SSTable compaction.
// Compare(a, b) returns true if a has higher priority (comes before b).
template <typename T, typename Compare = std::less<T>>
class MinHeap {
public:
    explicit MinHeap(Compare comp = Compare{}) : comp_(std::move(comp)) {}

    void push(const T& value) {
        data_.push_back(value);
        sift_up(data_.size() - 1);
    }

    void push(T&& value) {
        data_.push_back(std::move(value));
        sift_up(data_.size() - 1);
    }

    template <typename... Args>
    void emplace(Args&&... args) {
        data_.emplace_back(std::forward<Args>(args)...);
        sift_up(data_.size() - 1);
    }

    const T& top() const {
        if (data_.empty()) {
            throw std::out_of_range("MinHeap::top() called on empty heap");
        }
        return data_.front();
    }

    T pop() {
        if (data_.empty()) {
            throw std::out_of_range("MinHeap::pop() called on empty heap");
        }
        T result = std::move(data_.front());
        if (data_.size() > 1) {
            data_.front() = std::move(data_.back());
            data_.pop_back();
            sift_down(0);
        } else {
            data_.pop_back();
        }
        return result;
    }

    size_t size() const noexcept { return data_.size(); }
    bool empty() const noexcept { return data_.empty(); }
    void clear() noexcept { data_.clear(); }
    void reserve(size_t n) { data_.reserve(n); }

private:
    void sift_up(size_t idx) {
        while (idx > 0) {
            size_t parent = (idx - 1) / 2;
            if (comp_(data_[idx], data_[parent])) {
                std::swap(data_[idx], data_[parent]);
                idx = parent;
            } else {
                break;
            }
        }
    }

    void sift_down(size_t idx) {
        const size_t n = data_.size();
        while (true) {
            size_t left = 2 * idx + 1;
            size_t right = 2 * idx + 2;
            size_t best = idx;
            if (left < n && comp_(data_[left], data_[best])) {
                best = left;
            }
            if (right < n && comp_(data_[right], data_[best])) {
                best = right;
            }
            if (best != idx) {
                std::swap(data_[idx], data_[best]);
                idx = best;
            } else {
                break;
            }
        }
    }

    std::vector<T> data_;
    Compare comp_;
};

}  // namespace atlas
