#pragma once

// Единое вычисление «зависимого» типа ([fact.owner]/[fact.single-derivation]): `@[dependent@]`-контракт по TypeId,
// наследование (базы/абстрактный шаблон), элементный тип контейнеров. Второго набора
// строковых имён классов у потребителей нет.

#include "types/group.hpp"
#include "types/inheritance.hpp"
#include "types/registry/annotation_facts.hpp"
#include "types/registry/reference_contract_of.hpp"
#include "types/registry/type_hierarchy.hpp"
#include "types/type/data_record_access.hpp"
#include "types/type_read.hpp"
#include "types/type/data_kind.hpp"
#include "types/type_id.hpp"
#include "types/typekind.hpp"

#include <cstddef>
#include <set>
#include <vector>

namespace trust {

/// Контракт `@[dependent@]` у типа (с учётом баз и абстрактного шаблона-владельца).
[[nodiscard]] inline bool isDependentTypeContract(TypeId id, const TypeReadModel& reg, const TypeAnnotationFacts& facts) {
    return visitTypeHierarchy(id, reg, [&](TypeId canonical) { return facts.isDependentTypeMarked(canonical); });
}

/// Типовые АРГУМЕНТЫ инстанса шаблона (нативный `::-`/`=`, record-шаблон): потенциальные
/// элементы контейнера. Value-аргументы (`kTemplateValue`) и template-param-узлы пропускаются;
/// `Tuple` — единственный структурный (не шаблонный) контейнер с явными элементами.
inline void appendContainerElementTypes(TypeId id, const TypeReadModel& reg, std::vector<TypeId>& out) {
    if (id == INVALID_TYPE_ID) {
        return;
    }
    const TypeId canonical = reg.store().desugaredTypeId(id);
    if (const auto* tuple = reg.store().getTypeDataAs<TupleTypeData>(canonical); tuple != nullptr) {
        for (const TupleElementData& element : tuple->elements) {
            if (element.type.getTypeId() != INVALID_TYPE_ID) {
                out.push_back(element.type.getTypeId());
            }
        }
        return;
    }
    const auto addArg = [&](TypeId arg) {
        if (arg == INVALID_TYPE_ID) {
            return;
        }
        const TypeId canonicalArg = reg.store().desugaredTypeId(arg);
        if (reg.store().isTypeDataKind(canonicalArg, TypeDataKind::kTemplateValue) || reg.store().isTypeDataKind(canonicalArg, TypeDataKind::kTemplateParam)) {
            return;
        }
        out.push_back(arg);
    };
    if (const auto* nativeTemplate = reg.store().getTypeDataAs<NativeTemplateTypeData>(canonical);
        nativeTemplate != nullptr && nativeTemplate->templateOf != INVALID_TYPE_ID) {
        for (const TypeId arg : nativeTemplate->args) {
            addArg(arg);
        }
        return;
    }
    if (const auto* record = reg.store().getTypeDataAs<RecordTypeData>(canonical); record != nullptr) {
        if (RecordTypeAccess::templateOf(*record) != INVALID_TYPE_ID) {
            for (const TypeId arg : RecordTypeAccess::templateArgsOf(*record)) {
                addArg(arg);
            }
        }
    }
}

/// Тип — контейнер: размечен `@[container@]`-шаблон (инстанс наследует маркер через `templateOf`)
/// либо структурный `Tuple`/`Dictionary` (`Group::kDicts`). Не-контейнерный нативный шаблон
/// (итератор/обёртка) маркера не имеет и контейнером НЕ считается.
[[nodiscard]] inline bool isContainerType(TypeId id, const TypeReadModel& reg, const TypeAnnotationFacts& facts) {
    if (id == INVALID_TYPE_ID) {
        return false;
    }
    const TypeId canonical = reg.store().desugaredTypeId(id);
    if (reg.store().isTypeDataKind(canonical, TypeDataKind::kTuple)) {
        return true;
    }
    if (reg.groupOf(canonical) == Group::kDicts) {
        return true;
    }
    return visitTypeHierarchy(id, reg, [&](TypeId c) { return facts.isContainerTypeMarked(c); });
}

namespace dependent_type_detail {

/// Рекурсивная представление-проверка элемента: `dependent`-заём → контракт типа → элемент
/// контейнера (с защитой от циклов рекурсивных шаблонов). Сырые нативные ссылки (`ptr`/`ref`)
/// сюда НЕ входят: они принадлежат NativeRefHook (NR1–NR4), а не контракту `@[dependent@]`.
[[nodiscard]] inline bool isDependentViewTypeImpl(TypeId id, const TypeReadModel& reg, const TypeAnnotationFacts& facts, std::set<TypeId>& visiting) {
    if (id == INVALID_TYPE_ID) {
        return false;
    }
    // Контракт ссылки — единый вход: borrow-представление (`dependent`, `@[dependent@]`-класс)
    // или невладеющий view; прочие ссылочные виды (owning/нативные) — не представление.
    if (const std::optional<ReferenceContract> contract = resolveReferenceContract(id, reg, facts); contract.has_value()) {
        if (contract->has(kCapBorrow)) {
            return true;
        }
        if (contract->isReference()) {
            return false;
        }
    }
    if (!isContainerType(id, reg, facts)) {
        return false;
    }
    const TypeId canonical = reg.store().desugaredTypeId(id);
    if (!visiting.insert(canonical).second) {
        return false;
    }
    std::vector<TypeId> elements;
    appendContainerElementTypes(canonical, reg, elements);
    for (const TypeId element : elements) {
        if (isDependentViewTypeImpl(element, reg, facts, visiting)) {
            return true;
        }
    }
    return false;
}

} // namespace dependent_type_detail

/// Контейнер с зависимым/ссылочным типом элемента: переменная такого типа — носитель
/// зависимостей (контроль на уровне элемента; элемент проверяется рекурсивно).
[[nodiscard]] inline bool hasDependentElementType(TypeId id, const TypeReadModel& reg, const TypeAnnotationFacts& facts) {
    if (!isContainerType(id, reg, facts)) {
        return false;
    }
    std::vector<TypeId> elements;
    appendContainerElementTypes(id, reg, elements);
    std::set<TypeId> visiting;
    for (const TypeId element : elements) {
        if (dependent_type_detail::isDependentViewTypeImpl(element, reg, facts, visiting)) {
            return true;
        }
    }
    return false;
}

/// Тип значения — зависимое производное представление (`@[dependent@]`-контракт/наследование/
/// контейнер зависимых элементов). Сырые нативные ссылки исключены (NativeRefHook).
[[nodiscard]] inline bool isDependentViewType(TypeId id, const TypeReadModel& reg, const TypeAnnotationFacts& facts) {
    std::set<TypeId> visiting;
    return dependent_type_detail::isDependentViewTypeImpl(id, reg, facts, visiting);
}

/// Контейнер — носитель зависимых элементов: статически зависимый элементный тип ЛИБО
/// динамический структурный контейнер (`Dictionary`), не имеющий объявленного элементного типа.
/// Единая точка для потребителей: вставка/вызов с view-аргументом делает получателя носителем.
[[nodiscard]] inline bool containerHoldsDependentElements(TypeId id, const TypeReadModel& reg, const TypeAnnotationFacts& facts) {
    if (!isContainerType(id, reg, facts)) {
        return false;
    }
    return reg.groupOf(reg.store().desugaredTypeId(id)) == Group::kDicts || hasDependentElementType(id, reg, facts);
}

/// Тип значения — представление (view): сырой view-вид ссылки (`ptr`/`ref`/`rref`)
/// ЛИБО зависимый тип (`isDependentViewType`). Единая точка «результат — представление».
[[nodiscard]] inline bool isViewValueType(TypeId id, const TypeReadModel& reg, const TypeAnnotationFacts& facts) {
    if (id == INVALID_TYPE_ID) {
        return false;
    }
    if (isDependentViewType(id, reg, facts)) {
        return true;
    }
    const std::optional<ReferenceContract> contract = resolveReferenceContract(id, reg, facts);
    return contract.has_value() && contract->has(kCapView);
}

} // namespace trust
