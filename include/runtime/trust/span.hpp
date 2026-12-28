#pragma once

// C++-поддержка view-типа `std::span<Elem>` (C++20) / его C++11-реализации `trust::Span<Elem>`
// (companion `stdlib/builtin/span.hpp`) + trust-хелперы, у которых нет C++-аналога:
// `byteSpanOf`, `stringFromBytes`, `spanFind`, конверсия литерала в байтовый view.
// НЕ владеют буфером; контракт времени жизни задаётся на стороне языка `@[dependent@]`.

#include <cstddef>
#include <cstdint>
#include <string>

#include "trust/unicode.hpp"
#include "stdlib/builtin/span.hpp"

namespace trust {

#if __cplusplus >= 202002L
template <class E>
using SpanView = std::span<E>;
#else
template <class E>
using SpanView = Span<E>;
#endif

/// (const char*, len) -> SpanView<const std::uint8_t>: C-ABI-буфер `char*` как байты
/// (NUL/невалидный UTF-8 допустимы).
inline SpanView<const std::uint8_t> byteSpanOfPtr(const char* data, std::uint64_t len) noexcept {
    return SpanView<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(data), static_cast<std::size_t>(len));
}

/// Статический литерал (`const char*`) -> SpanView<const std::uint8_t>: target-directed
/// view-конверсия литерала в `std::span<Byte>` (переинтерпретация `char` как байтов).
inline SpanView<const std::uint8_t> byteSpanOfLiteral(const char* data, std::size_t len) noexcept {
    return SpanView<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(data), len);
}

/// SpanView<Byte> -> std::string: ЯВНАЯ валидация UTF-8 (строгий кодек). Невалидная
/// последовательность — исключение; NUL сохраняется.
inline std::string stringFromBytes(SpanView<const std::uint8_t> bytes) {
    const char* chars = reinterpret_cast<const char*>(bytes.data());
    (void)unicode::decode(chars, static_cast<std::size_t>(bytes.size()));
    return std::string(chars, static_cast<std::size_t>(bytes.size()));
}

/// SpanView<Elem> -> владеющий Container: материализация диапазона (элемент `const T` копируется в `T`).
template <class Container, class Elem>
inline Container spanToVector(SpanView<Elem> source) {
    return Container(source.data(), source.data() + source.size());
}

/// Поиск подпоследовательности `needle` в `haystack` (в элементах): индекс или -1.
/// C++ `<span>` не имеет `find`; хелпер — trust-расширение (единая логика для любого `Elem`).
template <class Elem>
inline std::int64_t spanFind(SpanView<const Elem> haystack, SpanView<const Elem> needle) noexcept {
    if (needle.empty()) {
        return 0;
    }
    if (needle.size() > haystack.size()) {
        return -1;
    }
    for (std::size_t i = 0; i + needle.size() <= haystack.size(); ++i) {
        bool match = true;
        for (std::size_t j = 0; j < needle.size(); ++j) {
            if (!(haystack[i + j] == needle[j])) {
                match = false;
                break;
            }
        }
        if (match) {
            return static_cast<std::int64_t>(i);
        }
    }
    return -1;
}

} // namespace trust
