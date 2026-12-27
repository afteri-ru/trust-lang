#pragma once

// Единые предикаты типа: связь по контракту value/reference и словарный операнд.
// Отношение ПОДТИПА живёт в единственном владельце `types/type_subtype.hpp::isSubtypeOf`.

#include "types/group.hpp"
#include "types/inheritance.hpp"
#include "types/names.hpp"
#include "types/type_id.hpp"
#include "types/type_read.hpp"
#include "types/typekind.hpp"

#include <optional>

namespace trust {

// :Dict по каноническому id (spread-merge `[]= ... dict`).
inline bool isDictTypeId(const TypeReadModel& reg, TypeId tid) noexcept {
    if (tid == INVALID_TYPE_ID) {
        return false;
    }
    return reg.store().desugaredTypeId(tid) == reg.getType(type::Dict);
}

/// Получатель — const-объект (вызов не-const метода запрещён, C++ const-correctness).
/// Два канона константности (CONST.md/REFType.md §15.3): у ССЫЛОЧНОГО типа константность цели
/// закодирована в pointee-const identity (`isConstView`), а top-level const умного вида —
/// константность ПРИВЯЗКИ (через const `shared_ptr` pointee мутировать можно); у значения
/// const-объект — top-level `QualType::isConst`. ЕДИНЫЙ предикат для проверки получателя.
[[nodiscard]] inline bool isConstReceiver(QualType state) noexcept {
    if (!state.isValid()) {
        return false;
    }
    if (typeRefOf(state.getTypeId()).has_value()) {
        return isConstView(state);
    }
    return state.isConst();
}

// Полиморфен ли тип: есть хотя бы один виртуальный метод (свой или унаследованный из баз).
// Нужен там, где C++-кодоген требует полиморфный источник (`dynamic_cast`, номинал-каст `~>`).
inline bool typeHasVirtualMethodOf(const TypeReadModel& read, TypeId type) {
    if (type == INVALID_TYPE_ID) {
        return false;
    }
    for (const MethodKey& key : read.methods().memberKeysOf(type)) {
        const std::optional<MethodRef> ref = read.methods().findMethodInfo(type, key);
        if (!ref.has_value()) {
            continue;
        }
        for (const CallableOverload& entry : ref->entries) {
            if (entry.isVirtual) {
                return true;
            }
        }
    }
    return false;
}

} // namespace trust
