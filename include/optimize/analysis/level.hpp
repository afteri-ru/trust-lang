#pragma once

// Зона «уровень представления и словарь политики»: ОДИН X-macro список задаёт enum `ReprLevel`,
// cli-имена (значения флага `-farg-type-limit` и текст диагностики) и отображаемый текст.
// Имена уровней живут ТОЛЬКО в `kReprLevelNames`; `ReprLevelInfo` добавляет тег и отображаемый текст.
// Словарь значений флага — ЭТОТ ЖЕ список (`kReprLevelNames` передаётся в метаданные флага).
//
// Порядок списка = widen-порядок (concrete < variant < any) = порядок значений enum.

#include "diag/flag_values.hpp"
#include "utils/error.hpp"

#include <array>
#include <cstddef>
#include <optional>
#include <string_view>

namespace trust::optimize {

#define REPR_LEVEL_LIST(M)                                          \
    M(Concrete, "concrete", "T1", "concrete")                       \
    M(Variant, "variant", "T2", "closed set of incomparable types") \
    M(Any, "any", "T3", "trust::Any")

enum class ReprLevel : unsigned {
#define REPR_LEVEL_ENUM(name, cli, tag, display) name,
    REPR_LEVEL_LIST(REPR_LEVEL_ENUM)
#undef REPR_LEVEL_ENUM
};

/// Порог политики `-farg-type-limit` — СИЛЬНЫЙ тип: уровень и порог нельзя молча переставить
/// в аргументах вызова (`reportRepresentation(..., limit, level, ...)`). Default — `Variant`.
class ReprLimit {
  public:
    constexpr ReprLimit() noexcept = default;
    explicit constexpr ReprLimit(ReprLevel level) noexcept
    : m_level(level) {}
    [[nodiscard]] constexpr ReprLevel level() const noexcept { return m_level; }

  private:
    ReprLevel m_level = ReprLevel::Variant;
};

/// Имена уровней (cli-значения флага) — ОДИН носитель словаря.
inline constexpr auto kReprLevelNames = std::to_array<std::string_view>({
#define REPR_LEVEL_CLI(name, cli, tag, display) cli,
    REPR_LEVEL_LIST(REPR_LEVEL_CLI)
#undef REPR_LEVEL_CLI
});

/// Тег (T1/T2/T3) и отображаемый текст уровня.
struct ReprLevelInfo {
    std::string_view tag;
    std::string_view display;
};

inline constexpr auto kReprLevels = std::to_array<ReprLevelInfo>({
#define REPR_LEVEL_INFO(name, cli, tag, display) ReprLevelInfo{tag, display},
    REPR_LEVEL_LIST(REPR_LEVEL_INFO)
#undef REPR_LEVEL_INFO
});

static_assert(std::size(kReprLevels) == std::size(kReprLevelNames) && std::size(kReprLevels) == static_cast<std::size_t>(ReprLevel::Any) + 1,
              "ReprLevel list defines the closed set: an entry (and its cli name) for every level, in widen order");
static_assert(static_cast<unsigned>(ReprLevel::Concrete) < static_cast<unsigned>(ReprLevel::Variant) &&
                  static_cast<unsigned>(ReprLevel::Variant) < static_cast<unsigned>(ReprLevel::Any),
              "ReprLevel order defines the widen order (concrete < variant < any)");

/// Запись уровня; неизвестное значение enum — ICE (пустого сентинела нет).
[[nodiscard]] inline const ReprLevelInfo& reprLevelInfo(ReprLevel level) {
    const std::size_t index = static_cast<std::size_t>(level);
    EXPECT(index < kReprLevels.size() && "unknown representation level: the enum is the closed set");
    return kReprLevels[index];
}

[[nodiscard]] inline std::string_view reprLevelName(ReprLevel level) {
    const std::size_t index = static_cast<std::size_t>(level);
    EXPECT(index < kReprLevelNames.size() && "unknown representation level: the enum is the closed set");
    return kReprLevelNames[index];
}
[[nodiscard]] inline std::string_view reprLevelTag(ReprLevel level) {
    return reprLevelInfo(level).tag;
}
/// Отображаемое имя уровня в диагностике (без C++-синтаксиса набора).
[[nodiscard]] inline std::string_view reprLevelDisplay(ReprLevel level) {
    return reprLevelInfo(level).display;
}

/// Допустим ли уровень как значение `-farg-type-limit` (валидатор реестра флагов и парсер стадии).
[[nodiscard]] inline std::optional<ReprLevel> reprLevelByCli(std::string_view value) noexcept {
    for (std::size_t index = 0; index < kReprLevelNames.size(); ++index) {
        if (kReprLevelNames[index] == value) {
            return static_cast<ReprLevel>(index);
        }
    }
    return std::nullopt;
}

[[nodiscard]] inline bool isValidReprLimitName(std::string_view value) noexcept {
    return reprLevelByCli(value).has_value();
}

[[nodiscard]] inline ReprLimit parseReprLimit(std::string_view value) {
    const std::optional<ReprLevel> level = reprLevelByCli(value);
    if (!level.has_value()) {
        FAULT("invalid arg-type-limit '{}': expected '{}'", value, joinFlagValues(kReprLevelNames));
    }
    return ReprLimit{*level};
}

/// Уровень превышает порог политики.
[[nodiscard]] inline bool exceeds(ReprLevel level, ReprLimit limit) noexcept {
    return static_cast<unsigned>(level) > static_cast<unsigned>(limit.level());
}

} // namespace trust::optimize