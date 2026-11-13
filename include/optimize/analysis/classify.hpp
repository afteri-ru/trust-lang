#pragma once

// Классификатор уровня представления — ЕДИНСТВЕННЫЙ (R2). Отдельный заголовок: `level.hpp`
// (словарь/политика) включается из `diag.hpp` и не должен тянуть типы (циклический порядок include).
// ⚠ Порядок include важен: `union_closure.hpp` раскрывает `type_predicates` до собственного тела
// (иначе `isTypeSetType` оказался бы не объявлен при включении predicates раньше type_system).

#include "optimize/analysis/level.hpp"
#include "types/union_closure.hpp"

namespace trust::optimize {

/// Уровень представления типа/значения после раскрытия алиасов: INVALID/Auto/Any — открытый (T3),
/// набор — закрытый (T2), иначе конкретный (T1). Та же композиция «открытости», что в `closedUnionOf`.
[[nodiscard]] inline ReprLevel reprLevelOf(TypeId rep, const TypeReadModel& reg) noexcept {
    if (rep == INVALID_TYPE_ID || isAnyType(rep, reg) || isAutoType(rep, reg)) {
        return ReprLevel::Any;
    }
    if (isTypeSetType(rep, reg)) {
        return ReprLevel::Variant;
    }
    return ReprLevel::Concrete;
}

} // namespace trust::optimize