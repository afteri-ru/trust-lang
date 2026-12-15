// Перечень целевых стандартов C++ и свёртка набора стандартов видимости в диапазоны
// `@[cpp_std(...)]`. Диапазон — ПОЛУОТКРЫТЫЙ [first, last): `cpp_std("c++20","c++23")` = c++20
// и новее, но не c++23 и новее (проверено на trustc 0.7.0). Один владелец перечня — kAllStandards.
#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace trust_import {

/// Стандарт C++ как номер версии (11, 14, 17, 20, 23, 26): единственное представление сравнимого
/// факта. Текстовое написание (`c++20`) строится из него.
struct CppStandard {
    int year = 0;

    [[nodiscard]] std::string name() const;
    friend bool operator==(const CppStandard& a, const CppStandard& b) noexcept { return a.year == b.year; }
    friend bool operator<(const CppStandard& a, const CppStandard& b) noexcept { return a.year < b.year; }
};

/// Полный поддерживаемый набор — единственный источник перечня стандартов.
inline constexpr int kStandardYears[] = {11, 14, 17, 20, 23, 26};

[[nodiscard]] const std::vector<CppStandard>& allStandards();

/// Разбор одного стандарта: `c++20`, `c++11`. Неизвестное значение — `std::nullopt`
/// (вызывающий обязан сформировать диагностику: тихий fallback запрещён).
[[nodiscard]] std::optional<CppStandard> parseStandard(std::string_view text);

/// Разбор списка через запятую: `c++11,c++20` ПЛЮС ключевое слово `all` (полный набор).
/// Неизвестный элемент — `std::nullopt`.
[[nodiscard]] std::optional<std::vector<CppStandard>> parseStandardList(std::string_view text);

/// Диапазон видимости сущности. `last` пуст — «до последнего поддерживаемого стандарта включительно».
struct StandardRange {
    CppStandard first;
    std::optional<CppStandard> last;

    [[nodiscard]] bool contains(CppStandard standard) const;
};

/// Свёртка набора стандартов (отсортированного по возрастанию) в минимальный набор
/// непересекающихся диапазонов. Разрыв в наборе даёт несколько диапазонов.
[[nodiscard]] std::vector<StandardRange> foldToRanges(const std::vector<CppStandard>& visible);

/// Текст аргументов `cpp_std(...)` для диапазона: `"c++20"` либо `"c++11","c++17"`.
[[nodiscard]] std::string rangeArguments(const StandardRange& range);

/// Покрывает ли диапазон весь запрошенный набор (тогда атрибут не нужен).
[[nodiscard]] bool coversAll(const StandardRange& range, const std::vector<CppStandard>& requested);

/// Перечень поддерживаемых стандартов и смысл окна (`--list-standards`).
[[nodiscard]] std::string standardsCatalogText();

} // namespace trust_import