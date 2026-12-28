#pragma once
// C++-поддержка встроенных строк — СВОБОДНЫЕ рантайм-примитивы (класс строки = std::basic_string).
// Интерфейс (методы) объявляет stdlib/core/stdcpp/string.src (модуль <string>); методы без
// C++-аналога (trim/chars/конверсии семейств) привязаны к этим свободным хелперам (`%trust::…`).
// Заголовок включает <string> и кодеки; специализаций std::hash/std::formatter для строк не нужно —
// std предоставляет их для std::basic_string.

#include <cstddef>
#include <string>
#include <type_traits>

#include "trust/type_state.hpp"
#include "trust/unicode.hpp"

namespace trust {

// `IteratorCore` — ТОЛЬКО forward-объявление: type-erased курсор определён в `@stdlib/iterator.hpp`
// (библиотечный слой). `str_chars` инстанцируется ЛИШЬ при его вызове, когда заголовок итератора
// уже подключён (возвращаемый тип — `Iterator<CharT, 2, 0>` из того же заголовка), поэтому
// рантайм-заголовок НЕ тянет библиотеку итератора (без include-циклов).
template <class T, class Cap, class Dir>
class IteratorCore;
struct RandomAccessCapTag;
struct ForwardDirTag;

// trim(): срез без ведущих/замыкающих ASCII-пробельных элементов.
template <class Elem, class Traits, class Alloc>
[[nodiscard]] std::basic_string<Elem, Traits, Alloc> str_trim(const std::basic_string<Elem, Traits, Alloc>& s) {
    const Elem ws[] = {static_cast<Elem>(' '),  static_cast<Elem>('\t'), static_cast<Elem>('\n'), static_cast<Elem>('\r'),
                       static_cast<Elem>('\f'), static_cast<Elem>('\v'), static_cast<Elem>(0)};
    const std::size_t b = s.find_first_not_of(ws);
    if (b == std::basic_string<Elem, Traits, Alloc>::npos) {
        return std::basic_string<Elem, Traits, Alloc>();
    }
    const std::size_t e = s.find_last_not_of(ws);
    return s.substr(b, e - b + 1);
}

// chars(): итератор по элементам (borrowed; Cap=2 random-access, Dir=0 прямой).
template <class Elem, class Traits, class Alloc>
IteratorCore<Elem, RandomAccessCapTag, ForwardDirTag> str_chars(const std::basic_string<Elem, Traits, Alloc>& s) {
    return IteratorCore<Elem, RandomAccessCapTag, ForwardDirTag>(s);
}

// Рантайм-примитив встроенного строкового оператора повторения (`s * n` / `n * s`): строка того
// же семейства, счётчик — целое. Неположительный счётчик даёт пустую строку (как Python/Ruby).
// Реализация одна для всех семейств (элемент — параметр шаблона).
template <class StrT, class IntT>
StrT str_repeat(const StrT& s, IntT count) {
    StrT out;
    // Неположительный счётчик → пустая строка (как Python/Ruby). `count > 0` корректно и для
    // знаковых, и для беззнаковых IntT (без `if constexpr`/`is_signed_v` — C++11).
    const std::size_t n = count > 0 ? static_cast<std::size_t>(count) : 0;
    out.reserve(s.size() * n);
    for (std::size_t i = 0; i < n; ++i) {
        out.append(s);
    }
    return out;
}

// Конверсии между семействами — единый кодек (decode → encode), `@trust/unicode.hpp`.
template <class Elem, class Traits, class Alloc>
[[nodiscard]] std::string str_toNarrow(const std::basic_string<Elem, Traits, Alloc>& s) {
    return unicode::toNarrow(s.data(), s.size());
}
#if defined(__cpp_char8_t)
// u8-семейство использует `char8_t` (C++20): хелпер доступен только под целевым стандартом >= c++20.
template <class Elem, class Traits, class Alloc>
[[nodiscard]] std::u8string str_toUtf8(const std::basic_string<Elem, Traits, Alloc>& s) {
    return unicode::toUtf8(s.data(), s.size());
}
#endif
template <class Elem, class Traits, class Alloc>
[[nodiscard]] std::u16string str_toUtf16(const std::basic_string<Elem, Traits, Alloc>& s) {
    return unicode::toUtf16(s.data(), s.size());
}
template <class Elem, class Traits, class Alloc>
[[nodiscard]] std::u32string str_toUtf32(const std::basic_string<Elem, Traits, Alloc>& s) {
    return unicode::toUtf32(s.data(), s.size());
}
template <class Elem, class Traits, class Alloc>
[[nodiscard]] std::wstring str_toWide(const std::basic_string<Elem, Traits, Alloc>& s) {
    return unicode::toWide(s.data(), s.size());
}

} // namespace trust
