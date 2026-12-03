#pragma once

// Единые предикаты типа: связь по контракту value/reference и словарный операнд.
// Отношение ПОДТИПА живёт в единственном владельце `types/type_subtype.hpp::isSubtypeOf`.

#include "types/group.hpp"
#include "types/inheritance.hpp"
#include "types/names.hpp"
#include "types/type_id.hpp"
#include "types/type_read.hpp"
#include "types/typekind.hpp"

namespace trust {

// :Dict по каноническому id (spread-merge `[]= ... dict`).
inline bool isDictTypeId(const TypeReadModel& reg, TypeId tid) noexcept {
    if (tid == INVALID_TYPE_ID) {
        return false;
    }
    return reg.store().desugaredTypeId(tid) == reg.getType(type::Dict);
}

// Тип несёт признак ссылки (отличный от kValue); учитывает составные RefTypeData.
inline bool isRefTypeId(TypeId tid) noexcept {
    if (tid == INVALID_TYPE_ID) {
        return false;
    }
    return typeRefOf(tid) != RefType::kValue;
}

} // namespace trust
