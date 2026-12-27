#pragma once

// ЕДИНЫЙ владелец правила потери точности/диапазона при числовой конверсии (TYPE.md:
// «Narrowing (с потерей точности): запрещён, только явный каст»). Используется семантикой
// в позициях присваивания/инициализации/возврата, элементов литералов и аргументов вызова;
// second-site перечни «float→int», «Float64→Float32» запрещены ([fact.owner]/[fact.single-derivation]).

#include "types/group.hpp"
#include "types/type_id.hpp"
#include "types/type_read.hpp"
#include "types/typekind.hpp"

namespace trust {

/// Теряет ли неявная конверсия `from -> to` точность/диапазон (вещественное → целое либо
/// вещественная группа к более узкой). Нечисловые конверсии проверяются другими владельцами.
[[nodiscard]] inline bool isLossyNumericConversion(const TypeReadModel& reg, TypeId from, TypeId to) {
    if (from == INVALID_TYPE_ID || to == INVALID_TYPE_ID) {
        return false;
    }
    const TypeId fc = reg.store().desugaredTypeId(from);
    const TypeId tc = reg.store().desugaredTypeId(to);
    const Group fg = typeGroupOf(getTypeKind(fc));
    const Group tg = typeGroupOf(getTypeKind(tc));
    if (!isArithmeticGroup(fg) || !isArithmeticGroup(tg)) {
        return false;
    }
    const bool fFloat = isFloatingGroup(fg);
    const bool tFloat = isFloatingGroup(tg);
    if (fFloat && !tFloat) {
        return true; // вещественное → целое: усечение/переполнение
    }
    if (fFloat && tFloat && fg == tg) {
        return typeDataOf(getTypeKind(tc)) < typeDataOf(getTypeKind(fc)); // сужение ширины float
    }
    return false;
}

} // namespace trust
