#pragma once

// Зона «использование функции»: сбор ФАКТОВ (наблюдение параметра, сайты вызова, использования,
// из которых сайты ненаблюдаемы). Решений и диагностик здесь нет: факты пишутся в
// `FunctionGroup::usage()`, решение — в `eligibility` ([write-point-check]). Обход — ЕДИНЫЙ семантический
// (`ast/owned_walk.hpp`): контракты, инварианты циклов, захваты лямбд и ссылки из атрибутов входят;
// `children()` — нет. Непрозрачность тела (`bodyHasCppEmbed`) — предикат узла, а не хранимый факт:
// его вычисляет точка политики (`admitUsage`).

#include "optimize/analysis/binding.hpp"

#include <unordered_set>

namespace trust {

class AstNodeBase;
class HirModule;

} // namespace trust

namespace trust::optimize {

/// Один полный обход HIR (детерминированный порядок — [determinism.reproducibility]) заполняет `group.usage` для всех групп
/// и возвращает множество объявлений, на которые ссылаются идентификаторы-значения (наблюдение
/// параметра — по идентичности объявления, не по тексту).
[[nodiscard]] std::unordered_set<const AstNodeBase*> collectUsage(const HirModule& hir, FunctionBinding& binding);

} // namespace trust::optimize