// Целевой стандарт C++ — ЕДИНЫЙ владелец уровней стандарта ([fact.owner]/[target.facts-owner]). Уровни и их C++-написание
// (для `build.conf -std=`) перечислены в ОДНОЙ X-macro таблице `TRUST_CPP_STANDARD_TABLE`; из неё
// генерируются enum, написание и год (сравнение уровней). Компонент НЕ зависит от `types`/`ast`.
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace trust {

// ЕДИНСТВЕННЫЙ источник перечня уровней стандарта: O(enum_name, cpp_spelling, year).
// Порядок = ВОЗРАСТАНИЕ уровня; год — числовой ключ сравнения «не ниже».
#define TRUST_CPP_STANDARD_TABLE(O) \
    O(Cpp11, "c++11", 2011)         \
    O(Cpp14, "c++14", 2014)         \
    O(Cpp17, "c++17", 2017)         \
    O(Cpp20, "c++20", 2020)         \
    O(Cpp23, "c++23", 2023)         \
    O(Cpp26, "c++26", 2026)

/// Уровень стандарта целевого C++ (генерируется из `TRUST_CPP_STANDARD_TABLE`).
enum class CppStandard : std::uint8_t {
#define TRUST_CPP_STANDARD_ENUM(name, spell, year) name,
    TRUST_CPP_STANDARD_TABLE(TRUST_CPP_STANDARD_ENUM)
#undef TRUST_CPP_STANDARD_ENUM
};

/// Каноническое C++-написание стандарта (`c++17`) — из единой таблицы.
[[nodiscard]] inline constexpr std::string_view cppStandardSpelling(CppStandard standard) noexcept {
    switch (standard) {
#define TRUST_CPP_STANDARD_NAME(name, spell, year) \
    case CppStandard::name:                        \
        return spell;
        TRUST_CPP_STANDARD_TABLE(TRUST_CPP_STANDARD_NAME)
#undef TRUST_CPP_STANDARD_NAME
    }
    return "c++23";
}

/// Числовой год стандарта — ключ сравнения уровней (единственное представление порядка).
[[nodiscard]] inline constexpr std::uint32_t cppStandardYear(CppStandard standard) noexcept {
    switch (standard) {
#define TRUST_CPP_STANDARD_YEAR(name, spell, year) \
    case CppStandard::name:                        \
        return year;
        TRUST_CPP_STANDARD_TABLE(TRUST_CPP_STANDARD_YEAR)
#undef TRUST_CPP_STANDARD_YEAR
    }
    return 0;
}

/// `have` не ниже `need` (уровень имеющегося стандарта ≥ требуемого).
[[nodiscard]] inline constexpr bool cppStandardAtLeast(CppStandard have, CppStandard need) noexcept {
    return cppStandardYear(have) >= cppStandardYear(need);
}

/// Разбор C++-написания стандарта (`c++17`, ...). Неизвестное значение → `nullopt`
/// («ответа нет», без выдуманного уровня: fail-closed).
[[nodiscard]] std::optional<CppStandard> parseCppStandard(std::string_view spelling) noexcept;

/// Список написаний всех уровней через `separator` (`c++11|c++14|...`) — из единой таблицы
/// (для диагностик/справки: перечень НЕ дублируется строкой).
[[nodiscard]] std::string cppStandardSpellingList(char separator = '|');

} // namespace trust
