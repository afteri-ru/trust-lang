#pragma once

// Единая точка обхода иерархии типа ([fact.owner]/[fact.single-derivation]): сам тип, `templateOf` нативного/record-шаблона,
// базы. Используется capability-предикатами (`@[container@]`, `@[ref_contract]` и др.);
// второго обхода иерархии у потребителей нет.

#include "types/inheritance.hpp"
#include "types/type/data_payload.hpp"
#include "types/type/data_record_access.hpp"
#include "types/type_id.hpp"
#include "types/type_read.hpp"
#include "types/typekind.hpp"

#include <set>
#include <vector>

namespace trust {

/// Вызывает `visit(canonical)` для каждого узла иерархии (циклозащищено). Возвращает результат
/// первого `visit`, вернувшего `true`; иначе `false`.
template <typename Visit>
[[nodiscard]] inline bool visitTypeHierarchy(TypeId id, const TypeReadModel& reg, Visit&& visit) {
    if (id == INVALID_TYPE_ID) {
        return false;
    }
    std::set<TypeId> visited;
    std::vector<TypeId> pending{id};
    while (!pending.empty()) {
        const TypeId current = pending.back();
        pending.pop_back();
        const TypeId canonical = reg.store().desugaredTypeId(current);
        if (!visited.insert(canonical).second) {
            continue;
        }
        if (visit(canonical)) {
            return true;
        }
        if (const auto* nativeTemplate = reg.store().getTypeDataAs<NativeTemplateTypeData>(canonical);
            nativeTemplate != nullptr && nativeTemplate->templateOf != INVALID_TYPE_ID) {
            pending.push_back(nativeTemplate->templateOf);
        }
        if (const auto* record = reg.store().getTypeDataAs<RecordTypeData>(canonical); record != nullptr) {
            if (const TypeId tmpl = RecordTypeAccess::templateOf(*record); tmpl != INVALID_TYPE_ID) {
                pending.push_back(tmpl);
            }
        }
        for (const BaseClass& base : reg.store().basesOf(canonical)) {
            if (base.type != INVALID_TYPE_ID) {
                pending.push_back(base.type);
            }
        }
    }
    return false;
}

} // namespace trust
