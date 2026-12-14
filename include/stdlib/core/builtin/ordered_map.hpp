// stdlib/builtin/ordered_map.hpp - insertion-ordered map for the Trust runtime.
// Delivery: package file `include/trust/... ` inside share/trust/stdlib.trust (available via -Istdlib/include).
// Ownership: owns keys/values (value semantics). Insertion order is preserved; keys are unique.
// Key hash/equality use std::hash<K>/std::equal_to<K> (like std::unordered_map<K,V>): a key type must
// provide them (strings/integers do; a user record must specialize std::hash and operator==).
#pragma once

#include <stdexcept>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <unordered_map>
#include <utility>
#include <vector>

namespace trust {

template <class K, class V>
class OrderedMap {
  public:
    using entry_type = std::pair<K, V>;

    [[nodiscard]] std::uint64_t size() const noexcept { return static_cast<std::uint64_t>(entries_.size()); }
    [[nodiscard]] bool empty() const noexcept { return entries_.empty(); }
    void clear() noexcept {
        entries_.clear();
        index_.clear();
    }

    [[nodiscard]] bool contains(const K& key) const { return index_.find(key) != index_.end(); }

    // Вставка/перезапись значения ключа; НОВЫЙ ключ добавляется В КОНЕЦ (порядок вставки сохраняется).
    void put(const K& key, const V& value) {
        const auto it = index_.find(key);
        if (it != index_.end()) {
            entries_[it->second].second = value;
            return;
        }
        index_.emplace(key, entries_.size());
        entries_.emplace_back(key, value);
    }

    [[nodiscard]] const V& at(const K& key) const {
        const auto it = index_.find(key);
        if (it == index_.end()) {
            throw std::runtime_error("trust::OrderedMap: key not found");
        }
        return entries_[it->second].second;
    }

    bool remove(const K& key) {
        const auto it = index_.find(key);
        if (it == index_.end()) {
            return false;
        }
        const std::size_t pos = it->second;
        entries_.erase(entries_.begin() + static_cast<std::ptrdiff_t>(pos));
        index_.erase(it);
        for (auto& kv : index_) {
            if (kv.second > pos) {
                --kv.second;
            }
        }
        return true;
    }

    [[nodiscard]] std::vector<K> keys() const {
        std::vector<K> out;
        out.reserve(entries_.size());
        for (const entry_type& entry : entries_) {
            out.push_back(entry.first);
        }
        return out;
    }

    [[nodiscard]] std::vector<V> values() const {
        std::vector<V> out;
        out.reserve(entries_.size());
        for (const entry_type& entry : entries_) {
            out.push_back(entry.second);
        }
        return out;
    }

    // Ключи в СОРТИРОВАННОМ порядке (требует operator< у K).
    [[nodiscard]] std::vector<K> sort_keys() const {
        std::vector<K> out = keys();
        std::sort(out.begin(), out.end());
        return out;
    }

  private:
    std::vector<entry_type> entries_;          // порядок вставки
    std::unordered_map<K, std::size_t> index_; // ключ -> позиция в entries_
};

} // namespace trust
