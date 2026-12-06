#pragma once

// trust::MetaInfo — единое значение статической рефлексии (аналог C++26 `std::meta::info`).
// Компайл-тайм значение полностью известно компилятору; в рантайм попадает только если реально
// МАТЕРИАЛИЗУЕТСЯ (сохранено/напечатано). Рантайм-носитель несёт identity типа и его имя.
#include "trust/type_state.hpp"
#include "trust/type_info.hpp"

#include <stdexcept>
#include <string>

namespace trust {

/// Значение статической рефлексии типа: identity типа + его каноническое имя (компайл-тайм строковый
/// литерал, сгенерированный кодогеном; печать — единым механизмом форматирования).
struct MetaInfo {
    TypeId type{INVALID_TYPE_ID};
    const char* name{nullptr};

    /// Равенство значений `:MetaInfo` по типовой ИДЕНТИЧНОСТИ (не по имени). Member-форма — контракт
    /// бэкенда для `_eq_` (как у `RuntimeTypeInfo`).
    [[nodiscard]] bool operator==(const MetaInfo& other) const noexcept { return getUnqualifiedType(type) == getUnqualifiedType(other.type); }
    [[nodiscard]] bool operator!=(const MetaInfo& other) const noexcept { return !(*this == other); }
};

/// ADL-точка печати (ось ДАННЫХ единого механизма `trust::printArg`): значение `:MetaInfo` печатается
/// своим каноническим именем типа. Единый владелец «как печатать MetaInfo» — здесь.
[[nodiscard]] inline std::string printData(const MetaInfo& value) {
    return value.name != nullptr ? std::string(value.name) : std::string("<unknown-type>");
}

} // namespace trust

// Печать значения `:MetaInfo` единым механизмом форматирования (`std::format`): специализация
// `std::formatter` (как у прочих рантайм-типов). Доступна при наличии `<format>` (C++20+).
#if defined(__cplusplus) && __cplusplus >= 202002L
#include <format>
#include <string_view>
template <>
struct std::formatter<trust::MetaInfo> : std::formatter<std::string_view> {
    template <class FormatContext>
    auto format(const trust::MetaInfo& value, FormatContext& ctx) const {
        return std::formatter<std::string_view>::format(std::string_view(value.name != nullptr ? value.name : "<unknown-type>"), ctx);
    }
};
#endif