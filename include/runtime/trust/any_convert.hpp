// trust/any_convert.hpp - типизированная конверсия из значения `:Any` (носитель Any).
// Public runtime header. Используется кодогенерацией для `:Type(expr)`, когда операнд — значение
// `:Any` (переменная/параметр/результат вызова либо элемент словаря): носитель Any
// (QualType + значение). Категория и размерность значения закодированы в identity QualType
// (TypeKind: Group|Data) и декодируются методами Any - автономно, без TypeSystem:
//   - числовой целевой тип ← kind-число       → checked_cast (контроль диапазона);
//   - std::string          ← kind-строка      → конверсия;
//   - иной целевой тип                          → std::any_cast (точное совпадение);
//   - несовместимое                              → std::runtime_error (не bad_any_cast).
// Зависит от stdlib/builtin/dict.hpp (Any) и trust/checked_cast.hpp.

#pragma once

#include <any>
#include <complex>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <type_traits>

#include "builtin/dict.hpp"
#include "checked_cast.hpp"
#include "trust/unicode.hpp"

namespace trust {

namespace detail {

/// Hex-вывод TypeKind (для диагностики неподдерживаемого каста).
[[nodiscard]] inline std::string kindHex(TypeKind kind) {
    std::string s(8, ' ');
    for (int i = 7; i >= 0; --i) {
        const uint8_t nib = static_cast<uint8_t>(kind >> (i * 4));
        s[7 - i] = nib < 10 ? static_cast<char>('0' + nib) : static_cast<char>('a' + nib - 10);
    }
    return s;
}

/// Извлечение числового значения из Any по TypeKind (число/bool). Не-число → исключение.
[[nodiscard]] inline long double typedToNumber(const Any& tv) {
    if (tv.isBool()) {
        if (const bool* p = std::get_if<bool>(&tv.storage)) {
            return *p ? 1.0L : 0.0L;
        }
    } else if (tv.isInteger()) {
        if (const int64_t* p = std::get_if<int64_t>(&tv.storage)) {
            return static_cast<long double>(*p);
        }
    } else if (tv.isUnsigned()) {
        if (const uint64_t* p = std::get_if<uint64_t>(&tv.storage)) {
            return static_cast<long double>(*p);
        }
    } else if (tv.isFloat()) {
        if (const double* p = std::get_if<double>(&tv.storage)) {
            return static_cast<long double>(*p);
        }
    } else if (tv.isRational()) {
        if (const Rational* p = std::get_if<Rational>(&tv.storage)) {
            return static_cast<long double>(p->GetAsNumber());
        }
    } else if (tv.isBigInteger()) {
        if (const BigInteger* p = std::get_if<BigInteger>(&tv.storage)) {
            return static_cast<long double>(p->GetAsNumber());
        }
    }
    // std::any-ветка (открытые типы / несоответствие) - попытка числовой конверсии.
    if (const std::any* a = std::get_if<std::any>(&tv.storage)) {
        return static_cast<long double>(anyToDouble(*a));
    }
    throw std::runtime_error("trust::any_to: dict element of kind 0x" + kindHex(kindOf(tv.type)) + " is not numeric");
}

/// Извлечение строки из Any по группе kStrings: StrChar — байты как есть, прочие семейства
/// перекодируются в UTF-8 единым кодеком. Не-строка → исключение.
[[nodiscard]] inline std::string typedToString(const Any& tv) {
    if (tv.isString()) {
        return anyUtf8Text(tv);
    }
    if (const std::any* a = std::get_if<std::any>(&tv.storage)) {
        return anyToString(*a);
    }
    throw std::runtime_error("trust::any_to: dict element of kind 0x" + kindHex(kindOf(tv.type)) + " is not a string");
}

/// Truthiness значения `Any`: bool — значение; числа/BigInteger/Rational — «не ноль»; строки —
/// непустота; std::any — bool/число/строка; иначе — исключение (тихого false нет).
[[nodiscard]] inline bool typedToBool(const Any& tv) {
    if (tv.isBool()) {
        if (const bool* p = std::get_if<bool>(&tv.storage)) {
            return *p;
        }
    }
    if (tv.isString()) {
        return !anyUtf8Text(tv).empty();
    }
    if (tv.isInteger() || tv.isUnsigned() || tv.isFloat() || tv.isRational() || tv.isBigInteger()) {
        return typedToNumber(tv) != 0.0L;
    }
    if (const std::any* a = std::get_if<std::any>(&tv.storage)) {
        if (const bool* b = std::any_cast<bool>(&*a)) {
            return *b;
        }
        if (const double* d = std::any_cast<double>(&*a)) {
            return *d != 0.0;
        }
        if (const int64_t* i = std::any_cast<int64_t>(&*a)) {
            return *i != 0;
        }
        if (const uint64_t* u = std::any_cast<uint64_t>(&*a)) {
            return *u != 0;
        }
        if (const std::string* s = std::any_cast<std::string>(&*a)) {
            return !s->empty();
        }
        throw std::runtime_error("trust::anyToBool: unsupported std::any value");
    }
    throw std::runtime_error("trust::anyToBool: value of kind 0x" + kindHex(kindOf(tv.type)) + " has no boolean conversion");
}

} // namespace detail

/// Логическая (truthiness) конверсия значения `Any` в `bool` — НЕ value-cast 0/1 (`any_to<bool>`).
/// Bool — значение; числа/BigInteger/Rational — «не ноль»; строки — непустота; `std::any` —
/// bool/число/строка; иначе — исключение (тихого `false` нет, AGENTS §5).
[[nodiscard]] inline bool anyToBool(const Any& tv) {
    return detail::typedToBool(tv);
}

/// Типизированная конверсия из элемента словаря (Any). Поведение зависит от To:
/// числовой (интеграл/float) - извлечение числа по kind + checked_cast; строковое семейство
/// (std::string/std::wstring/std::u8string/std::u16string/std::u32string и производные) - текст
/// через единый кодек; иначе - точный std::any_cast.
template <typename To>
[[nodiscard]] To any_to(const Any& tv) {
    if constexpr (std::is_arithmetic_v<To>) {
        return checked_cast<To>(detail::typedToNumber(tv));
    } else if constexpr (std::is_same_v<To, std::string> || std::is_base_of_v<std::string, To>) {
        // To — std::string или производный от него тип-строка (напр. trust::StrChar).
        return To(detail::typedToString(tv));
    } else if constexpr (std::is_same_v<To, std::wstring> || std::is_base_of_v<std::wstring, To>) {
        // Целевое широкое семейство: UTF-8 → wide единым кодеком (строгая проверка).
        return To(trust::unicode::toWide(std::string_view(detail::anyUtf8Text(tv))));
    }
#if defined(__cpp_char8_t)
    else if constexpr (std::is_same_v<To, std::u8string> || std::is_base_of_v<std::u8string, To>) {
        // Целевое семейство UTF-8: текст (UTF-8) валидируется единым кодеком.
        const std::string text = detail::anyUtf8Text(tv);
        return To(trust::unicode::encodeUtf8(trust::unicode::decode(std::string_view(text))));
    }
#endif
    else if constexpr (std::is_same_v<To, std::u16string> || std::is_base_of_v<std::u16string, To>) {
        const std::string text = detail::anyUtf8Text(tv);
        return To(trust::unicode::encodeUtf16(trust::unicode::decode(std::string_view(text))));
    } else if constexpr (std::is_same_v<To, std::u32string> || std::is_base_of_v<std::u32string, To>) {
        const std::string text = detail::anyUtf8Text(tv);
        return To(trust::unicode::encodeUtf32(trust::unicode::decode(std::string_view(text))));
    } else if constexpr (std::is_same_v<To, Any>) {
        // `:Any(expr)` — идентичность носителя (значение уже `:Any`).
        return tv;
    } else if constexpr (std::is_same_v<To, std::any>) {
        // Явная C++-интероп-конверсия значения `:Any` в std::any его естественного типа (см. Any::toAny).
        return tv.toAny();
    } else if constexpr (std::is_same_v<To, Rational>) {
        // Rational - быстрая ветка variant (по значению).
        if (const Rational* p = std::get_if<Rational>(&tv.storage)) {
            return *p;
        }
        throw std::bad_any_cast();
    } else if constexpr (std::is_same_v<To, BigInteger>) {
        // BigInteger - быстрая ветка variant (по значению).
        if (const BigInteger* p = std::get_if<BigInteger>(&tv.storage)) {
            return *p;
        }
        throw std::bad_any_cast();
    } else if constexpr (std::is_same_v<To, std::complex<double>> || std::is_same_v<To, std::complex<float>>) {
        // Complex - быстрая ветка variant (обобщение complex<double>).
        if (const std::complex<double>* p = std::get_if<std::complex<double>>(&tv.storage)) {
            return static_cast<To>(*p);
        }
        throw std::bad_any_cast();
    } else {
        // Иной целевой тип: точный std::any_cast из std::any-ветки (открытые типы, Dict и т.п.).
        if (const std::any* a = std::get_if<std::any>(&tv.storage)) {
            return std::any_cast<To>(*a);
        }
        throw std::bad_any_cast();
    }
}

} // namespace trust
