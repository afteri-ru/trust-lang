#pragma once
// C++-поддержка встроенных строк — КЛАСС-ШАБЛОН `trust::TString<Elem, Alloc>` и рантайм-примитивы.
// Класс определён ЗДЕСЬ, как у прочих встроенных типов: реализация — внешний C++-тип, который
// ИМПОРТИРУЕТСЯ из `stdlib/core/builtin/string.src` (форма `= %trust::TString`), а НЕ генерируется.
// Заголовок также даёт C++-алиасы ФИКСИРОВАННЫХ семейств (для привязок string.src), базовый
// контейнер (<string>), Unicode-кодеки и std::formatter-специализации.

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <type_traits>
#include <utility>

// `std::format` (C++20) нужен только специализациям formatter; под низким стандартом
// format-поддержка недоступна, и заголовок использует ТОЛЬКО доступное.
#if __cplusplus >= 202002L
#include "trust/format_support.hpp"
#endif
#include "trust/type_state.hpp"
#include "trust/unicode.hpp"

namespace trust {

// Класс-шаблон `trust::TString`: элемент + АЛЛОКАТОР (по умолчанию `std::allocator<Elem>`, как
// `std::basic_string<CharT, Traits, Alloc>`). Семейство строки = ТИП ЭЛЕМЕНТА (первый аргумент).
// Дефолт `Alloc` задаётся ЕДИНОЖДЫ здесь (первое объявление шаблона).
template <class Elem, class Alloc = std::allocator<Elem>>
class TString;

// `IteratorCore` — ТОЛЬКО forward-объявление: type-erased курсор определён в `@stdlib/iterator.hpp`
// (библиотечный слой). Метод `chars()` инстанцируется ЛИШЬ при его вызове, когда заголовок
// итератора уже подключён (возвращаемый тип `IterRandomAccess<Elem>` — из того же заголовка),
// поэтому рантайм-заголовок НЕ тянет библиотеку итератора (без include-циклов).
template <class T, bool Reverse>
class IteratorCore;

// C++-spelling фиксированных семейств — проекция ЕДИНОГО перечня `TRUST_STRING_FAMILY_TABLE`
// (список семейств — там же; здесь только C++-алиасы). `StrChar8` использует `char8_t` (C++20):
// алиас объявляется ТОЛЬКО при его доступности — под низким стандартом u8-семейство недоступно
// (использование `Char8`/`StrChar8` отвергается декларативным `@[cpp_std("c++20")]` на типе).
using StrChar = TString<char>;
#if defined(__cpp_char8_t)
using StrChar8 = TString<char8_t>;
#endif
using StrChar16 = TString<char16_t>;
using StrChar32 = TString<char32_t>;
using StrWChar = TString<wchar_t>;

// Класс `trust::TString<Elem, Alloc>` — производный от `std::basic_string<Elem, char_traits<Elem>,
// Alloc>`: наследует члены и конструкторы базиса (`using Base::Base;`), добавляет конвертирующий
// конструктор из базовой строки и методы, невыразимые нативной привязкой `%member` рантайма
// (`trim`, `chars`, конверсии семейств).
template <class Elem, class Alloc>
class TString : public std::basic_string<Elem, std::char_traits<Elem>, Alloc> {
  public:
    using Base = std::basic_string<Elem, std::char_traits<Elem>, Alloc>;
    using Base::Base;
    // Конвертирующий конструктор из ПЕРВОГО базиса: код, возвращающий базовый C++-тип, неявно
    // даёт `TString`. Ограничение `U == Base` не перехватывает посторонние типы (в т.ч. сам `TString`).
    template <class U, class = typename std::enable_if<std::is_same<typename std::remove_cv<typename std::remove_reference<U>::type>::type, Base>::value>::type>
    TString(U&& b)
    : Base(std::forward<U>(b)) {}
    // trim(): срез без ведущих/замыкающих ASCII-пробельных элементов (тот же набор, что trust::Span::trim).
    TString trim() const {
        const Elem ws[] = {static_cast<Elem>(' '),  static_cast<Elem>('\t'), static_cast<Elem>('\n'), static_cast<Elem>('\r'),
                           static_cast<Elem>('\f'), static_cast<Elem>('\v'), static_cast<Elem>(0)};
        const std::size_t b = this->find_first_not_of(ws);
        if (b == std::basic_string<Elem>::npos) {
            return TString();
        }
        const std::size_t e = this->find_last_not_of(ws);
        return TString(this->substr(b, e - b + 1));
    }
    // Итератор по элементам (borrowed; направление/способность — вид `IterRandomAccess`).
    IteratorCore<Elem, false> chars() const { return IteratorCore<Elem, false>(*this); }
    // Конверсии между семействами — единый кодек (decode → encode), `@trust/unicode.hpp`.
    TString<char> toNarrow() const { return TString<char>(trust::unicode::toNarrow(this->data(), this->size())); }
#if defined(__cpp_char8_t)
    // u8-семейство использует `char8_t` (C++20): метод доступен только под целевым стандартом >= c++20.
    TString<char8_t> toUtf8() const { return TString<char8_t>(trust::unicode::toUtf8(this->data(), this->size())); }
#endif
    TString<char16_t> toUtf16() const { return TString<char16_t>(trust::unicode::toUtf16(this->data(), this->size())); }
    TString<char32_t> toUtf32() const { return TString<char32_t>(trust::unicode::toUtf32(this->data(), this->size())); }
    TString<wchar_t> toWide() const { return TString<wchar_t>(trust::unicode::toWide(this->data(), this->size())); }
};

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

} // namespace trust

// `std::hash`-специализация для семейств строк: делает `trust::TString<Elem, Alloc>` (и его
// фиксированные алиасы `StrChar`/`StrChar16`/...) hashable-ключом `std::unordered_map`/
// `std::unordered_set`. Хеш только ЧИТАЕТ строку (без указателей/арифметики), поэтому
// безопасен; `std::equal_to` работает через унаследованный `operator==` `basic_string`.
// Семейство входит в тип, поэтому хеши разных семейств не смешиваются.
namespace std {
template <class Elem, class Alloc>
struct hash<trust::TString<Elem, Alloc>> {
    std::size_t operator()(const trust::TString<Elem, Alloc>& s) const noexcept {
        std::size_t h = 0;
        for (const Elem& c : s) {
            h = h * 131u + static_cast<std::size_t>(c);
        }
        return h;
    }
};
} // namespace std
