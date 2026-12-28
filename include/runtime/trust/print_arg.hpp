// trust/print_arg.hpp - единый вход понижения аргумента печати (механизм печати языковых типов).
// Delivery: package file `include/trust/print_arg.hpp` inside share/trust/stdlib.trust.
//
// Единая точка приведения аргумента печати к форме, форматируемой std::format:
//   - ЯЗЫКОВОЙ тип (enum/variant/record) отдаёт текстовую форму ADL-точкой `printData(value)`
//     (ось ДАННЫХ; для enum/variant — hidden friend рантайм-базиса trust::Enum/trust::Variant,
//     для record — сгенерированная кодогеном функция в namespace записи); C++-ИМЯ типа при этом
//     не участвует, поэтому печать работает и для вложенного типа шаблон-владельца (`Box<T>::Type`),
//     для которого `std::formatter`-специализация невыразима.
//   - КОНТЕЙНЕР (std::array/std::vector/std::optional) и VIEW-тип (`std::span`) рендерят
//     элементы/буфер ТЕМ ЖЕ единым входом (рекурсивно) и отдают строку — НЕ полагается на нативный
//     range-форматтер, который требует `std::formatter<элемент>` (для языкового элемента его нет):
//     `std::span<Byte>` — как hex-дамп, прочие `std::span<Elem>` — как список `[…]`;
//     `std::string_view` печатается штатным `std::formatter`.
//   - Прочие типы (скаляры, строки, нативные рантайм-типы: std::string/Tensor/BigInteger/Rational/Range/
//     Dict/Any/Nominal) НЕ изменяются и форматируются своим существующим std::formatter.
//
// Один владелец факта «как печатать языковой тип» — ADL-точка `printData` ([fact.owner]); per-type
// std::formatter для языковых типов не генерируется.

#pragma once

#if __cplusplus >= 202002L
#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <type_traits>
#include <vector>

#include "trust/format_support.hpp"
#include "trust/span.hpp"

// Печать языковых типов использует `concepts`/`std::format` (C++20) — заголовок целиком
// включается только при доступности стандарта.
namespace trust {

namespace detail {

/// Печатаемость языкового типа (ось ДАННЫХ) — ADL-точка `printData(value)`, отдающая текстовую форму
/// (строка). Имя находится ТОЛЬКО по ADL: для enum/variant — hidden friend рантайм-базиса
/// (trust::Enum/trust::Variant, trust/enum.hpp, trust/variant.hpp), для record — сгенерированная
/// кодогеном функция в namespace записи. C++-имя типа в контракте НЕ участвует (работает и для
/// вложенного типа шаблон-владельца). Нативные типы (строка/Tensor/... ) `printData` НЕ объявляют.
template <class T>
concept HasPrintData = requires(const T& value) {
    { printData(value) } -> std::convertible_to<std::string>;
};

/// ЕДИНЫЙ рендер значения печати в строку: понижение единым входом `printArg` + `std::format`.
/// Объявлен ДО контейнерных перегрузок `printArg` (они его вызывают), определён ПОСЛЕ — тогда в теле
/// видны ВСЕ перегрузки `printArg` (обычный поиск имени в точке определения шаблона). Публичная
/// обёртка — `trust::printText` (её использует инлайн-рендер полей записи).
template <class T>
std::string stringify(const T& value);

} // namespace detail

/// Аргумент печати языкового типа (ось ДАННЫХ) — его ADL-форма `printData(value)`.
template <class T>
    requires detail::HasPrintData<T>
[[nodiscard]] std::string printArg(const T& value) {
    return printData(value);
}

/// Аргумент печати нативного/скалярного типа — без изменений (форматируется своим std::formatter).
/// FAIL-CLOSED: тип без printable-формы (ни `printData`, ни `std::formatter`) даёт явную диагностику
/// компилятора в точке `std::format` (единый владелец предиката печатаемости — система типов C++/формат,
/// [fact.owner]: рукописного перечня «что печатается» здесь нет).
template <class T>
[[nodiscard]] const T& printArg(const T& value) noexcept {
    return value;
}

/// Строковое значение любого семейства (`std::basic_string<Elem, Traits, Alloc>`): обёртка печати
/// `StringPrint` — текст перекодируется в кодировку контекста `std::format` (char/wchar_t).
template <class Elem, class Traits, class Alloc>
[[nodiscard]] detail::StringPrint<std::basic_string<Elem, Traits, Alloc>> printArg(const std::basic_string<Elem, Traits, Alloc>& value) noexcept {
    return detail::StringPrint<std::basic_string<Elem, Traits, Alloc>>{value};
}

// Контейнеры: элементы рендерятся тем же единым входом (рекурсия), результат — строка.

template <class Elem, std::size_t N>
[[nodiscard]] std::string printArg(const std::array<Elem, N>& value) {
    std::string out = "[";
    for (std::size_t i = 0; i < N; ++i) {
        if (i != 0) {
            out += ", ";
        }
        out += detail::stringify(value[i]);
    }
    out += "]";
    return out;
}

template <class Elem, class Alloc>
[[nodiscard]] std::string printArg(const std::vector<Elem, Alloc>& value) {
    std::string out = "[";
    for (std::size_t i = 0; i < value.size(); ++i) {
        if (i != 0) {
            out += ", ";
        }
        const Elem& elem = value[i];
        out += detail::stringify(elem);
    }
    out += "]";
    return out;
}

template <class Elem>
[[nodiscard]] std::string printArg(const std::optional<Elem>& value) {
    if (!value.has_value()) {
        return "_";
    }
    return detail::stringify(*value);
}

// View-тип `std::span<Elem>` (C++-ABI `std::span<const Elem>`): buf печатается единым входом;
// байтовый `std::span<Byte>` — hex-дамп.

template <class Elem>
[[nodiscard]] std::string printArg(const std::span<Elem>& value) {
    if constexpr (std::is_same_v<std::remove_const_t<Elem>, std::uint8_t>) {
        static constexpr char kHexDigits[] = "0123456789abcdef";
        std::string out = "0x";
        out.reserve(2 + value.size() * 2);
        for (std::size_t i = 0; i < value.size(); ++i) {
            const std::uint8_t byte = static_cast<std::uint8_t>(value[i]);
            out.push_back(kHexDigits[(byte >> 4) & 0x0FU]);
            out.push_back(kHexDigits[byte & 0x0FU]);
        }
        return out;
    }
    std::string out = "[";
    for (std::size_t i = 0; i < value.size(); ++i) {
        if (i != 0) {
            out += ", ";
        }
        out += detail::stringify(value[i]);
    }
    out += "]";
    return out;
}

/// Текст ЗНАЧЕНИЯ (единый рендер в строку): понижается `printArg` и форматируется `std::format`.
/// Точка входа для инлайн-рендера полей записи (поле → текст) и для контейнерных элементов.
template <class T>
[[nodiscard]] std::string printText(const T& value) {
    return detail::stringify(value);
}

namespace detail {

template <class T>
std::string stringify(const T& value) {
    return std::format("{}", printArg(value));
}

} // namespace detail

} // namespace trust

#else // C++11..17: минимальный fallback (печать «как есть»; текстовую форму даёт trust::format)

#include <string>

#include "stdlib/builtin/format.hpp"

namespace trust {

template <class T>
const T& printArg(const T& value) noexcept {
    return value;
}

template <class T>
std::string printText(const T& value) {
    return format_detail::toText(value);
}

} // namespace trust

#endif // __cplusplus >= 202002L
