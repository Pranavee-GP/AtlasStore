#pragma once

#include "atlas/common/types.hpp"
#include "atlas/ds/bplus_tree.hpp"
#include "atlas/ds/hash_map.hpp"

#include <limits>
#include <shared_mutex>
#include <string>
#include <utility>
#include <vector>

namespace atlas {

// Abstract secondary index interface.
class IIndex {
public:
    virtual ~IIndex() = default;
    virtual void index_record(const Key& key, const Value& value) = 0;
    virtual void remove_record(const Key& key) = 0;
    virtual std::vector<Key> query_equals(
        const std::string& field,
        const std::string& value,
        size_t limit = std::numeric_limits<size_t>::max()) const = 0;
    virtual void clear() = 0;
    virtual size_t indexed_entry_count() const = 0;
};

// Secondary attribute index supporting both semicolon-separated ("k1=v1;k2=v2")
// and flat JSON object ({"k1":"v1","k2":"v2"}) value payloads via atlas::BPlusTree.
class IndexManager : public IIndex {
public:
    static std::vector<std::pair<std::string, std::string>> extract_attributes(const Value& value);

    void index_record(const Key& key, const Value& value) override;
    void remove_record(const Key& key) override;

    std::vector<Key> query_equals(
        const std::string& field,
        const std::string& value,
        size_t limit = std::numeric_limits<size_t>::max()) const override;

    void clear() override;
    size_t indexed_entry_count() const override;

private:
    static constexpr char kSep = '\x1f';
    static std::string make_composite(
        const std::string& field, const std::string& val, const Key& key);

    void remove_record_locked(const Key& key);

    mutable std::shared_mutex mu_;
    BPlusTree<std::string, uint8_t, 32> secondary_tree_;
    HashMap<Key, std::vector<std::string>> reverse_entries_;
};

}  // namespace atlas
