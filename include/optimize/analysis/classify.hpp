#pragma once

// Классификатор уровня представления — ЕДИНСТВЕННЫЙ ([fact.single-derivation]). «Открытость» — предикат владельца `types`
// (`isOpenRepresentationMember`), композиция правила здесь не повторяется.

#include "optimize/analysis/level.hpp"
#include "types/union_closure.hpp"

namespace trust::optimize {

/// Уровень представления ЗНАЧЕНИЯ одиночного типа после раскрытия алиасов: открытый член набора
/// (INVALID/Auto/Any) — T3, тип-набор — T2, иначе конкретный — T1. «Открытость» — единый предикат
/// владельца `types` (`isOpenRepresentationMember`), а не собственная композиция. Не путать со
/// сводимостью НАБОРА аргументов (`closedUnionOf`: член-набор → kMemberIsSet, иной вопрос).
[[nodiscard]] inline ReprLevel valueLevelOf(TypeId rep, const TypeReadModel& reg) noexcept {
    if (isOpenRepresentationMember(rep, reg)) {
        return ReprLevel::Any;
    }
    if (isTypeSetType(rep, reg)) {
        return ReprLevel::Variant;
    }
    return ReprLevel::Concrete;
}

} // namespace trust::optimize