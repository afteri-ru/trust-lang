#pragma once

// Member-extension support for the `\stdcpp\*` container models: pulls the STL headers AND defines
// the free-function adapters whose C++ member signature is not 1:1 with the trust declaration
// (declared as `.insert(k: K, v: V): Void := %trust::mapInsert ...;` → `trust::mapInsert((m), k, v)`).
// Used as the single namespace-block `@[include@]` of the map/unordered_map models (a scope carries
// one include, so the STL header must come in transitively from here).

#include <functional>
#include <map>
#include <optional>
#include <unordered_map>
#include <utility>

namespace trust {

/// `std::map`/`std::unordered_map` node value type — `std::pair<const Key, T>` (константный ключ).
/// Дефолтный аллокатор этих контейнеров — `std::allocator<std::pair<const Key, T>>`, и libstdc++
/// статически требует совпадения `Alloc::value_type` с `value_type` контейнера. У TrustLang нет
/// `const`-квалифицированного типового аргумента, поэтому модель берёт этот алиас как value_type
/// аллокатора (тип тот же — alias, не второй тип).
template <class K, class V>
using MapValue = std::pair<const K, V>;

/// `std::map::insert` (and `std::unordered_map::insert`) take a `value_type` (pair), not `(key, value)`.
template <class M, class K, class V>
void mapInsert(M& m, const K& k, const V& v) {
    m.insert(typename M::value_type(k, v));
}

/// `find` as a TrustLang `:Optional<V>` (iterator types are not part of the model): empty if absent.
template <class M, class K>
std::optional<typename M::mapped_type> mapFind(const M& m, const K& k) {
    const auto it = m.find(k);
    return it == m.end() ? std::optional<typename M::mapped_type>() : std::optional<typename M::mapped_type>(it->second);
}

} // namespace trust
