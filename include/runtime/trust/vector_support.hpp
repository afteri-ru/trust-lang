#pragma once

// Bounds-checked positional insert/erase for `:Vector` (C++11-compatible; must not pull
// C++17-only headers into the `@[cpp_std("c++11")@]` Vector model).

#include <cstddef>
#include <cstdint>
#include <stdexcept>

#if __cplusplus >= 201703L
#include "trust/error.hpp"
#endif

namespace trust {

template <class V>
void vecInsert(V& v, std::uint64_t pos, const typename V::value_type& value) {
    if (pos > v.size()) {
#if __cplusplus >= 201703L
        throw trust::Error("Vector.insert: position out of range");
#else
        throw std::out_of_range("Vector.insert: position out of range");
#endif
    }
    v.insert(v.begin() + static_cast<std::ptrdiff_t>(pos), value);
}

template <class V>
void vecErase(V& v, std::uint64_t pos) {
    if (pos >= v.size()) {
#if __cplusplus >= 201703L
        throw trust::Error("Vector.erase: position out of range");
#else
        throw std::out_of_range("Vector.erase: position out of range");
#endif
    }
    v.erase(v.begin() + static_cast<std::ptrdiff_t>(pos));
}

} // namespace trust
