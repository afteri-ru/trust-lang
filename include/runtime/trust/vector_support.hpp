#pragma once

// Bounds-checked positional insert/erase for `:Vector` (C++11-compatible; must not pull
// C++17-only headers into the `@[cpp_std("c++11")@]` Vector model).

#include <cstddef>
#include <cstdint>
#include <stdexcept>

namespace trust {

template <class V>
void vecInsert(V& v, std::uint64_t pos, const typename V::value_type& value) {
    if (pos > v.size()) {
        throw std::out_of_range("std::vector::insert: position out of range");
    }
    v.insert(v.begin() + static_cast<std::ptrdiff_t>(pos), value);
}

// `insert(pos, count, value)` (индексная форма C++ `insert(it, count, value)`): count значений в позицию.
template <class V>
void vecInsert(V& v, std::uint64_t pos, std::uint64_t count, const typename V::value_type& value) {
    if (pos > v.size()) {
        throw std::out_of_range("std::vector::insert: position out of range");
    }
    v.insert(v.begin() + static_cast<std::ptrdiff_t>(pos), static_cast<typename V::size_type>(count), value);
}

template <class V>
void vecErase(V& v, std::uint64_t pos) {
    if (pos >= v.size()) {
        throw std::out_of_range("std::vector::erase: position out of range");
    }
    v.erase(v.begin() + static_cast<std::ptrdiff_t>(pos));
}

// `erase(pos, count)` (индексная форма C++ `erase(first, last)`): удалить `count` элементов с позиции.
template <class V>
void vecErase(V& v, std::uint64_t pos, std::uint64_t count) {
    const std::uint64_t size = static_cast<std::uint64_t>(v.size());
    if (pos > size || count > size - pos) {
        throw std::out_of_range("std::vector::erase: range out of range");
    }
    const auto first = v.begin() + static_cast<std::ptrdiff_t>(pos);
    v.erase(first, first + static_cast<std::ptrdiff_t>(count));
}

} // namespace trust
