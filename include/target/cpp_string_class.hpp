#pragma once

// C++-орфография стандартных строковых классов — целевой факт ([target.facts-owner]), единственный владелец.
// Нужна семантике для распознавания допустимой явной конверсии `StrChar` → `std::string`
// (узкий семейный класс) без хардкода C++-имени в `semantic`.

#include <string_view>

namespace trust {

/// Имя стандартного C++ класса строки, совместимого с `StrChar` (узкая строка).
[[nodiscard]] inline constexpr bool isCppNarrowStringClass(std::string_view cppName) noexcept {
    return cppName == "std::string";
}

} // namespace trust
