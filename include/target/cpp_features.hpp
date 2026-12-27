// Каталог C++-конструкций СГЕНЕРИРОВАННОГО кода и минимального уровня стандарта, требуемого для
// каждой ([target.facts-owner]): целевой факт контракта бэкенда, а не языковой модели. ЕДИНСТВЕННЫЙ источник —
// X-macro `TRUST_CPP_FEATURE_TABLE`; из неё генерируются enum и минимальный стандарт. Проверка
// «стандарт цели ниже требуемого» — по этому каталогу (fail-closed, без тихого fallback).
#pragma once

#include "target/cpp_standard.hpp"

#include <cstdint>
#include <string_view>

namespace trust {

// ЕДИНСТВЕННЫЙ перечень: O(enum_name, min_standard). Минимальный стандарт — уровень, ниже которого
// конструкция невыразима (проверка `cppStandardAtLeast`). Полный состав — КАЖДАЯ стандарт-зависимая
// конструкция генерируемого C++ (проверка семантикой на точке использования, fail-closed).
#define TRUST_CPP_FEATURE_TABLE(O)       \
    O(StdAttrDeprecated, Cpp14)          \
    O(IfConstexpr, Cpp17)                \
    O(StdAttrNodiscard, Cpp17)           \
    O(StdAttrMaybeUnused, Cpp17)         \
    O(TypeTraitsVariableTemplate, Cpp17) \
    O(StdFormat, Cpp20)                  \
    O(Consteval, Cpp20)                  \
    O(Constinit, Cpp20)                  \
    O(BranchHintAttr, Cpp20)             \
    O(NoUniqueAddress, Cpp20)            \
    O(RequiresClause, Cpp20)             \
    O(DesignatedInitializer, Cpp20)      \
    O(Coroutines, Cpp20)                 \
    O(IfConsteval, Cpp23)

/// C++-конструкции генерируемого кода, выразимые только начиная с некоторого стандарта.
enum class CppFeature : std::uint8_t {
#define TRUST_CPP_FEATURE_ENUM(name, minstd) name,
    TRUST_CPP_FEATURE_TABLE(TRUST_CPP_FEATURE_ENUM)
#undef TRUST_CPP_FEATURE_ENUM
};

/// Минимальный стандарт, на котором конструкция `feature` выразима (из единой таблицы).
[[nodiscard]] inline constexpr CppStandard cppFeatureMinStandard(CppFeature feature) noexcept {
    switch (feature) {
#define TRUST_CPP_FEATURE_MIN(name, minstd) \
    case CppFeature::name:                  \
        return CppStandard::minstd;
        TRUST_CPP_FEATURE_TABLE(TRUST_CPP_FEATURE_MIN)
#undef TRUST_CPP_FEATURE_MIN
    }
    return CppStandard::Cpp11;
}

/// Символическое имя конструкции — для диагностик (единственный источник написания).
[[nodiscard]] inline constexpr std::string_view cppFeatureName(CppFeature feature) noexcept {
    switch (feature) {
#define TRUST_CPP_FEATURE_NAME(name, minstd) \
    case CppFeature::name:                   \
        return #name;
        TRUST_CPP_FEATURE_TABLE(TRUST_CPP_FEATURE_NAME)
#undef TRUST_CPP_FEATURE_NAME
    }
    return "?";
}

} // namespace trust
