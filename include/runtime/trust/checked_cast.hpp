// trust/checked_cast.hpp - checked numeric cast with a range check.
// Delivery: package file `include/trust/checked_cast.hpp` inside share/trust/stdlib.trust (available via -Istdlib/include).

#pragma once

#include <cstdint>
#include <limits>
#include <type_traits>

#include "assert.hpp"
#include "error.hpp"

namespace trust {

/// Явное приведение с проверкой диапазона. Для целочисленного СТРОГОГО сужения
/// (source шире цели) проверяет, что значение влезает в диапазон цели, иначе -
/// бросает перехватываемое `trust::Error` (ловится `try`/`catch(e:Error)` и `catch(_)`).
/// Опциональные `file`/`line` (из кодогена) дают сообщение с позицией `.src`.
/// Для не-сужений / не-целых - plain static_cast.
template <typename To, typename From>
To checked_cast(From v, const char* file = nullptr, int line = 0) {
    if constexpr (std::is_integral_v<To> && std::is_integral_v<From> && (sizeof(From) > sizeof(To))) {
        // Строгое сужение. Нижняя граница применима только когда From знаковый:
        // для беззнакового From отрицательный min<To> заведомо меньше любого v >= 0,
        // а static_cast<From>(min<To>) оборачивается в огромное число - сравнение v < huge
        // сработало бы ложно для всех нормальных значений (баг unsigned → signed).
        auto fail = [&]() -> void {
            if (file != nullptr && line > 0) {
                throw trust::Error(trust::formatMessage(file, line, "checked_cast: value out of range for target type"));
            }
            throw trust::Error("checked_cast: value out of range for target type");
        };
        if constexpr (std::is_signed_v<From>) {
            if (v < static_cast<From>(std::numeric_limits<To>::min())) {
                fail();
            }
        }
        if (v > static_cast<From>(std::numeric_limits<To>::max())) {
            fail();
        }
    }
    return static_cast<To>(v);
}

} // namespace trust
