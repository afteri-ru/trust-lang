#pragma once

// Единый аксессор контракта ссылки ([fact.owner]): встроенный RefType -> referenceContractOf; импортируемый
// тип с @[ref_contract] (.src, наследование templateOf/базы) -> сохранённый ReferenceContract;
// иначе nullopt (тип не ссылочный).

#include "types/registry/annotation_facts.hpp"
#include "types/registry/type_hierarchy.hpp"
#include "types/type/reference_contract.hpp"
#include "types/type/ref_modifiers.hpp"
#include "types/type_id.hpp"
#include "types/type_read.hpp"
#include "types/typekind.hpp"

#include <optional>

namespace trust {

/// Pointee ссылочного типа: встроенный вид (`getPointeeType`) либо импортируемый шаблон
/// (первый типовой аргумент инстанса). Единая точка для анализов, работающих с контрактом.
[[nodiscard]] inline TypeId referencePointeeOf(TypeId type, const TypeReadModel& reg) {
    const TypeId canonical = reg.store().desugaredTypeId(type);
    if (typeRefOf(canonical).has_value()) {
        return reg.store().getPointeeType(canonical);
    }
    if (reg.store().isNativeTemplateType(canonical)) {
        const auto args = reg.store().nativeTemplateArgs(canonical);
        if (!args.empty()) {
            return args.front();
        }
    }
    return INVALID_TYPE_ID;
}

/// Контракт ссылки типа `id` (встроенный вид ИЛИ объявленный в `.src` импортируемый тип).
/// Оси `access`/`guard` у встроенного вида выводятся из модификаторов узла (политика/impl);
/// `borrow` — capability контракта `@[dependent@]` (наследуется через базы/`templateOf`).
[[nodiscard]] inline std::optional<ReferenceContract> resolveReferenceContract(TypeId id, const TypeReadModel& reg, const TypeAnnotationFacts& facts) {
    if (id == INVALID_TYPE_ID) {
        return std::nullopt;
    }
    const TypeId canonical = reg.store().desugaredTypeId(id);
    const std::optional<RefType> refKind = typeRefOf(canonical);
    if (refKind.has_value()) {
        ReferenceContract contract = referenceContractOf(*refKind);
        if ((contract.ownership == RefOwnership::kShared || contract.ownership == RefOwnership::kWeak) &&
            (refAccessPolicyOf(reg.store(), canonical) != INVALID_TYPE_ID || refImplOf(reg.store(), canonical) != INVALID_TYPE_ID)) {
            contract.access = RefAccessMode::kGuarded;
            contract.guard = RefGuardKind::kLocker;
        }
        return contract;
    }
    // Импортируемый тип/шаблон: контракт объявлен в `.src` на объявлении; инстанс наследует его
    // через `templateOf` (как `@[container@]`/`@[dependent@]`), базы — тоже.
    std::optional<ReferenceContract> marked;
    bool dependent = false;
    const bool halted = visitTypeHierarchy(id, reg, [&](TypeId candidate) {
        if (!marked.has_value()) {
            marked = facts.refContractOf(candidate);
        }
        if (facts.isDependentTypeMarked(candidate)) {
            dependent = true;
        }
        return marked.has_value() && dependent;
    });
    (void)halted;
    if (marked.has_value()) {
        ReferenceContract contract = *marked;
        if (dependent) {
            contract.capabilities |= static_cast<std::uint32_t>(kCapBorrow);
        }
        return contract;
    }
    if (dependent) {
        ReferenceContract contract;
        contract.ownership = RefOwnership::kValue;
        contract.capabilities = static_cast<std::uint32_t>(kCapBorrow);
        return contract;
    }
    return std::nullopt;
}

} // namespace trust
