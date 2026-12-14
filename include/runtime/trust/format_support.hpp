#pragma once

// std::format — C++20: весь заголовок включается только при доступности стандарта.
#if __cplusplus >= 202002L
// std::format-поддержка ГЕНЕРИРУЕМЫХ trust-классов строк — РАНТАЙМ-ПРИМИТИВ.
//
// Специализация `std::formatter<...>` невыразима в TrustLang, поэтому живёт в примитиве: классы
// строк генерируются из stdlib/builtin/string.src, а формат-поддержка подключается include'ом на
// объявлении типа. Специализации ссылаются на НЕПОЛНЫЕ типы (только объявление) — это законно:
// перекодировка значения выполняется в точке инстанцирования форматирования, где тип уже определён.
//
// ФОРМАТИРУЕТСЯ ЗНАЧЕНИЕ любого строкового семейства: текст перекодируется в кодировку КОНТЕКСТА
// формата (char → UTF-8, wchar_t → wide) единым кодеком (unicode.hpp). Форматная строка может быть
// только char/wchar_t (std::format не принимает u8/u/U форматные строки).

#include <cstdint>
#include <format>
#include <memory>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

#include "trust/unicode.hpp"

namespace trust {
// Форвард-объявление класса `trust::TString` (полное определение — в `string_support.hpp`).
template <class Elem, class Alloc>
class TString;

namespace detail {

/// Элемент буфера строки (по сигнатуре const data()): char / char8_t / char16_t / char32_t / wchar_t.
template <class Str>
using StringElementOf = std::remove_cv_t<std::remove_pointer_t<decltype(std::declval<const Str&>().data())>>;

/// Текст значения в кодировке контекста формата (char → UTF-8, wchar_t → wide). StrChar в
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

/// Общий форматтер строкового семейства: parse наследуется у форматтера std::basic_string<CharT>.
template <class Str, class CharT>
struct StringFormatter : std::formatter<std::basic_string<CharT>, CharT> {
    template <class FormatContext>
    auto format(const Str& value, FormatContext& ctx) const {
        return std::formatter<std::basic_string<CharT>, CharT>::format(formatTextOf<CharT>(value), ctx);
    }
};

} // namespace detail
} // namespace trust

namespace std {

template <class Elem, class Alloc, class CharT>
struct formatter<trust::TString<Elem, Alloc>, CharT> : trust::detail::StringFormatter<trust::TString<Elem, Alloc>, CharT> {};

} // namespace std
#endif // __cplusplus >= 202002L
