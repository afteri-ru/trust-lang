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

/// Извлечение строки из Any по TypeKind (StrChar→std::string, StrWide→сужение в
/// std::string). Не-строка → исключение.
[[nodiscard]] inline std::string typedToString(const Any& tv) {
    if (tv.isStrChar()) {
        if (const std::string* p = std::get_if<std::string>(&tv.storage)) {
            return *p;
        }
    } else if (tv.isStrWide()) {
        if (const std::wstring* p = std::get_if<std::wstring>(&tv.storage)) {
            return std::string(p->begin(), p->end()); // wide→narrow
        }
    }
    if (const std::any* a = std::get_if<std::any>(&tv.storage)) {
        return anyToString(*a);
    }
    throw std::runtime_error("trust::any_to: dict element of kind 0x" + kindHex(kindOf(tv.type)) + " is not a string");
}

} // namespace detail

/// Типизированная конверсия из элемента словаря (Any). Поведение зависит от To:
/// числовой (интеграл/float) - извлечение числа по kind + checked_cast; std::string - из
/// строки; иначе - точный std::any_cast.
template <typename To>
[[nodiscard]] To any_to(const Any& tv) {
    if constexpr (std::is_arithmetic_v<To>) {
        return checked_cast<To>(detail::typedToNumber(tv));
    } else if constexpr (std::is_same_v<To, std::string> || std::is_base_of_v<std::string, To>) {
        // To — std::string или производный от него тип-строка (напр. trust::StrChar).
        return To(detail::typedToString(tv));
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
