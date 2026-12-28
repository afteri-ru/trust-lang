// trust/checked_cast.hpp - checked numeric cast with a range check.
// Delivery: package file `include/trust/checked_cast.hpp` inside share/trust/stdlib.trust (available via -Istdlib/include).
// C++11-compatible (used by the C++11 fallback of std::optional/std::expected).

#pragma once

#include <cstdint>
#include <limits>
#include <type_traits>

#include <stdexcept>

#include "assert.hpp"

namespace trust {

namespace checked_cast_detail {

/// `From` знаковый: возможен выход ниже минимума `To`.
template <typename To, typename From>
typename std::enable_if<std::is_signed<From>::value, bool>::type below_min(From v) {
    return v < static_cast<From>(std::numeric_limits<To>::min());
}

/// `From` беззнаковый: отрицательного значения нет, минимум `To` недостижим снизу.
template <typename To, typename From>
typename std::enable_if<!std::is_signed<From>::value, bool>::type below_min(From) {
    return false;
}

constexpr bool is_narrow_integral(bool to_integral, bool from_integral, bool from_wider) {
    return to_integral && from_integral && from_wider;
}

/// Строгое сужение целого: проверка диапазона, нарушение — `std::range_error`.
template <typename To, typename From>
typename std::enable_if<is_narrow_integral(std::is_integral<To>::value, std::is_integral<From>::value, (sizeof(From) > sizeof(To))), To>::type
checked_cast_impl(From v, const char* file, int line) {
    auto fail = [&]() -> void {
        if (file != nullptr && line > 0) {
            throw std::range_error(trust::formatMessage(file, line, "checked_cast: value out of range for target type"));
        }
        throw std::range_error("checked_cast: value out of range for target type");
    };
    if (below_min<To>(v)) {
        fail();
    }
    if (v > static_cast<From>(std::numeric_limits<To>::max())) {
        fail();
    }
    return static_cast<To>(v);
}

/// Не сужение / не целые — обычное static_cast.
template <typename To, typename From>
typename std::enable_if<!is_narrow_integral(std::is_integral<To>::value, std::is_integral<From>::value, (sizeof(From) > sizeof(To))), To>::type
checked_cast_impl(From v, const char*, int) {
    return static_cast<To>(v);
}

} // namespace checked_cast_detail

/// Явное приведение с проверкой диапазона. Для целочисленного СТРОГОГО сужения
/// (source шире цели) проверяет, что значение влезает в диапазон цели, иначе -
/// бросает перехватываемое `std::range_error` (ловится `try`/`catch(e:std::exception)` и `catch(_)`).
/// Опциональные `file`/`line` (из кодогена) дают сообщение с позицией `.src`.
/// Для не-сужений / не-целых - plain static_cast.
template <typename To, typename From>
To checked_cast(From v, const char* file = nullptr, int line = 0) {
    return checked_cast_detail::checked_cast_impl<To>(v, file, line);
}

} // namespace trust
