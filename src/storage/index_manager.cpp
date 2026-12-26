#include "atlas/storage/index_manager.hpp"

#include <cctype>
#include <mutex>

namespace atlas {

namespace {

std::string trim(std::string_view sv) {
    size_t start = 0;
    while (start < sv.size() && std::isspace(static_cast<unsigned char>(sv[start]))) {
        ++start;
    }
    size_t end = sv.size();
    while (end > start && std::isspace(static_cast<unsigned char>(sv[end - 1]))) {
        --end;
    }
    return std::string(sv.substr(start, end - start));
}

bool is_valid_field_name(const std::string& s) {
    if (s.empty() || s.size() > 64) {
        return false;
    }
    for (unsigned char c : s) {
        if (!(std::isalnum(c) || c == '_' || c == '-' || c == '.')) {
            return false;
        }
    }
    return true;
}

}  // namespace

std::vector<std::pair<std::string, std::string>> IndexManager::extract_attributes(
    const Value& value) {
    std::vector<std::pair<std::string, std::string>> attrs;
    std::string trimmed = trim(value);
    if (trimmed.empty()) {
        return attrs;
    }

    // Format 1: Flat JSON object {"field":"val","field2":"val2"}
    if (trimmed.size() >= 2 && trimmed.front() == '{' && trimmed.back() == '}') {
        size_t i = 1;
        const size_t n = trimmed.size() - 1;
        auto skip_ws = [&]() {
            while (i < n && std::isspace(static_cast<unsigned char>(trimmed[i]))) {
                ++i;
            }
        };
        auto parse_quoted = [&]() -> std::optional<std::string> {
            skip_ws();
            if (i >= n || trimmed[i] != '"') {
                return std::nullopt;
            }
            ++i;
            std::string out;
            while (i < n && trimmed[i] != '"') {
                if (trimmed[i] == '\\' && i + 1 < n) {
                    ++i;
                }
                out.push_back(trimmed[i++]);
            }
            if (i >= n || trimmed[i] != '"') {
                return std::nullopt;
            }
            ++i;
            return out;
        };

        while (i < n) {
            skip_ws();
            if (i >= n) {
                break;
            }
            auto field = parse_quoted();
            if (!field.has_value()) {
                break;
            }
            skip_ws();
            if (i >= n || trimmed[i] != ':') {
                break;
            }
            ++i;
            skip_ws();
            std::string val;
            if (i < n && trimmed[i] == '"') {
                auto v = parse_quoted();
                if (!v.has_value()) {
                    break;
                }
                val = std::move(*v);
            } else {
                size_t start = i;
                while (i < n && trimmed[i] != ',') {
                    ++i;
                }
                val = trim(std::string_view(trimmed).substr(start, i - start));
            }
            if (is_valid_field_name(*field) && !val.empty() && val.find(kSep) == std::string::npos) {
                attrs.emplace_back(std::move(*field), std::move(val));
            }
            skip_ws();
            if (i < n && trimmed[i] == ',') {
                ++i;
            }
        }
        return attrs;
    }

    // Format 2: Semicolon-separated key=value pairs: "role=sde;team=storage"
    size_t start = 0;
    while (start < trimmed.size()) {
        size_t semi = trimmed.find(';', start);
        if (semi == std::string::npos) {
            semi = trimmed.size();
        }
        std::string_view part(trimmed.data() + start, semi - start);
        size_t eq = part.find('=');
        if (eq != std::string_view::npos && eq > 0 && eq + 1 < part.size()) {
            std::string field = trim(part.substr(0, eq));
            std::string val = trim(part.substr(eq + 1));
            if (is_valid_field_name(field) && !val.empty() && val.find(kSep) == std::string::npos) {
                attrs.emplace_back(std::move(field), std::move(val));
            }
        }
        start = semi + 1;
    }
    return attrs;
}

std::string IndexManager::make_composite(
    const std::string& field, const std::string& val, const Key& key) {
    std::string out;
    out.reserve(field.size() + val.size() + key.size() + 2);
    out.append(field);
    out.push_back(kSep);
    out.append(val);
    out.push_back(kSep);
    out.append(key);
    return out;
}

void IndexManager::index_record(const Key& key, const Value& value) {
    auto attrs = extract_attributes(value);
    std::unique_lock<std::shared_mutex> lock(mu_);
    remove_record_locked(key);
    if (attrs.empty()) {
        return;
    }
    std::vector<std::string> composites;
    composites.reserve(attrs.size());
    for (const auto& [field, val] : attrs) {
        std::string comp = make_composite(field, val, key);
        secondary_tree_.put(comp, 1U);
        composites.push_back(std::move(comp));
    }
    reverse_entries_.put(key, std::move(composites));
}

void IndexManager::remove_record(const Key& key) {
    std::unique_lock<std::shared_mutex> lock(mu_);
    remove_record_locked(key);
}

void IndexManager::remove_record_locked(const Key& key) {
    auto* existing = reverse_entries_.get(key);
    if (!existing) {
        return;
    }
    for (const auto& comp : *existing) {
        secondary_tree_.erase(comp);
    }
    reverse_entries_.erase(key);
}

std::vector<Key> IndexManager::query_equals(
    const std::string& field, const std::string& value, size_t limit) const {
    std::shared_lock<std::shared_mutex> lock(mu_);
    std::string prefix;
    prefix.reserve(field.size() + value.size() + 2);
    prefix.append(field);
    prefix.push_back(kSep);
    prefix.append(value);
    prefix.push_back(kSep);

    auto matches = secondary_tree_.scan_prefix(prefix, limit);
    std::vector<Key> keys;
    keys.reserve(matches.size());
    for (const auto& [comp, _] : matches) {
        keys.push_back(comp.substr(prefix.size()));
    }
    return keys;
}

void IndexManager::clear() {
    std::unique_lock<std::shared_mutex> lock(mu_);
    secondary_tree_.clear();
    reverse_entries_.clear();
}

size_t IndexManager::indexed_entry_count() const {
    std::shared_lock<std::shared_mutex> lock(mu_);
    return secondary_tree_.size();
}

}  // namespace atlas
