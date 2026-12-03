#pragma once
// C++-поддержка ГЕНЕРИРУЕМЫХ классов строк — рантайм-примитивы (не реализация trust-типа).
// Класс-шаблон строк (`Str<Elem, Family>`) ГЕНЕРИРУЕТСЯ из stdlib/builtin/string.src; здесь —
// только его forward-объявление и C++-алиасы ФИКСИРОВАННЫХ семейств (для EMBED-тел string.src),
// плюс базовый контейнер (<string>), Unicode-кодеки и std::formatter-специализации.

#include <cstddef>
#include <cstdint>
#include <string>
#include <type_traits>

#include "trust/format_support.hpp"
#include "trust/type_state.hpp"
#include "trust/unicode.hpp"

namespace trust {

// Сгенерированный из TrustLang шаблон: элемент + код семейства (целевая деталь представления).
template <class Elem, std::uint8_t Family>
class Str;

// C++-spelling фиксированных семейств — проекция ЕДИНОГО перечня `TRUST_STRING_FAMILY_TABLE`.
// StrTChar зависит от провайдера TChar и рендерится кодогеном как Str<TCharCpp, 6>, поэтому
// фиксированного alias не имеет.
#define TRUST_STRING_FAMILY_ALIAS(cppElem, familyCode, alias) using alias = Str<cppElem, familyCode>;
TRUST_STRING_FAMILY_TABLE(TRUST_STRING_FAMILY_ALIAS)
#undef TRUST_STRING_FAMILY_ALIAS

// Рантайм-примитив встроенного строкового оператора повторения (`s * n` / `n * s`): строка того
// же семейства, счётчик — целое. Неположительный счётчик даёт пустую строку (как Python/Ruby).
// Реализация одна для всех семейств (элемент — параметр шаблона); тело инстанцируется там, где
// `Str<Elem, Family>` полон (сгенерированный класс), поэтому forward-объявления достаточно.
template <class StrT, class IntT>
StrT str_repeat(const StrT& s, IntT count) {
    StrT out;
    if constexpr (std::is_signed_v<IntT>) {
        if (count <= 0) {
            return out;
        }
    } else if (count == 0) {
        return out;
    }
    out.reserve(s.size() * static_cast<std::size_t>(count));
    for (IntT i = 0; i < count; ++i) {
        out.append(s);
    }
    return out;
}

} // namespace trust