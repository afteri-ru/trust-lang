#pragma once

// std::format — C++20: весь заголовок включается только при доступности стандарта.
#if __cplusplus >= 202002L
// std::format-поддержка строковых значений ЛЮБОГО семейства (char/wchar_t/char8_t/char16_t/char32_t).
//
// Значение std::basic_string<Elem, Traits, Alloc> печатается через обёртку `StringPrint`
// (возвращается `trust::printArg`): текст перекодируется в кодировку КОНТЕКСТА формата
// (char → UTF-8, wchar_t → wide) единым кодеком `unicode.hpp`. Специализации std::formatter для
// std-типа `std::basic_string` не добавляются (их даёт std для своего контекста) — специализируется
// только собственная обёртка `trust::detail::StringPrint`.

#include <cstdint>
#include <format>
#include <memory>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

#include "trust/unicode.hpp"

namespace trust {
namespace detail {

/// Элемент буфера строки (по сигнатуре const data()): char / char8_t / char16_t / char32_t / wchar_t.
template <class Str>
using StringElementOf = std::remove_cv_t<std::remove_pointer_t<decltype(std::declval<const Str&>().data())>>;

/// Текст значения в кодировке контекста формата (char → UTF-8, wchar_t → wide). Узкая строка в
/// char-контексте — байты как есть; все прочие пары — через единый кодек (строгий контракт:
/// невалидная последовательность — исключение, без подмены U+FFFD).
template <class CharT, class Str>
[[nodiscard]] std::basic_string<CharT> formatTextOf(const Str& value) {
    using Elem = StringElementOf<Str>;
    const std::basic_string_view<Elem> text(value.data(), value.size());
    if constexpr (std::is_same_v<CharT, char>) {
        if constexpr (std::is_same_v<Elem, char>) {
            return std::string(text);
        } else {
            return trust::unicode::toNarrow(text);
        }
    } else {
        static_assert(std::is_same_v<CharT, wchar_t> && "trust strings support only char/wchar_t format contexts");
        if constexpr (std::is_same_v<Elem, wchar_t>) {
            return std::wstring(text);
        } else {
            return trust::unicode::toWide(text);
        }
    }
}

/// Обёртка печати строкового значения: хранит ссылку на значение; форматтер перекодирует его в
/// кодировку контекста std::format.
template <class Str>
struct StringPrint {
    const Str& value;
};

} // namespace detail
} // namespace trust

namespace std {

template <class Str, class CharT>
struct formatter<trust::detail::StringPrint<Str>, CharT> : std::formatter<std::basic_string<CharT>, CharT> {
    template <class FormatContext>
    auto format(const trust::detail::StringPrint<Str>& value, FormatContext& ctx) const {
        return std::formatter<std::basic_string<CharT>, CharT>::format(trust::detail::formatTextOf<CharT>(value.value), ctx);
    }
};

} // namespace std
#endif // __cplusplus >= 202002L
