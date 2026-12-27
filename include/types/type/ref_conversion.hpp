#pragma once

// ЕДИНЫЙ вход правила конверсии в позиции ([reference.operation-contract]): аргумент функции/конструктора, инициализация,
// присваивание, возврат, поле, элемент. Решение читается из таблицы `RefType × операция`
// (`types/type/ref_operation.hpp`) и владельца подтипа/ковариантности (`types/type_subtype.hpp`).
// Семантика только переводит диагностический ключ в `ErrorId` и печатает сообщение.

#include "types/type/ref_operation.hpp"
#include "types/type/reference_contract.hpp"
#include "types/registry/type_predicates.hpp"
#include "types/type_subtype.hpp"
#include "types/type_id.hpp"
#include "types/type_read.hpp"

#include <optional>

namespace trust {

/// Инициализация ссылочной обёртки ЗНАЧЕНИЕМ её pointee: value-источник либо (для вложенной
/// ссылки) источник, совпадающий с pointee. `unique` не копируется (move-only), поэтому его
/// значение не оборачивается неявно в другую обёртку.
[[nodiscard]] inline bool isRefValueWrapConversion(const TypeReadModel& reg, TypeId from, TypeId to) {
    const TypeId fc = reg.store().desugaredTypeId(from);
    const TypeId tc = reg.store().desugaredTypeId(to);
    const std::optional<RefType> tk = typeRefOf(tc);
    if (!tk.has_value()) {
        return false;
    }
    const std::optional<RefType> fk = typeRefOf(fc);
    if (!fk.has_value()) {
        // Функциональное значение (std::function/lambda) НЕ становится указателем/ссылкой на функцию:
        // обратная конверсия запрещена, это отдельное правило совместимости сигнатур.
        if (typeGroupOf(getTypeKind(fc)) == Group::kCallable) {
            return false;
        }
        // Значение оборачивается в ссылочную цель (таблица `kWrapFromValue` решает допустимость
        // вида; специальные конверсии — строковый литерал→C-строка, ковариантный upcast — на стороне
        // семантики/кодогена: `Derived` → `shared<Base>`).
        return true;
    }
    const ReferenceContract targetContract = referenceContractOf(*tk);
    if (!targetContract.isManaged()) {
        return false;
    }
    if (referenceContractOf(*fk).has(kCapMoveOnly)) {
        return false;
    }
    const TypeId tp = reg.store().getPointeeType(tc);
    return tp != INVALID_TYPE_ID && reg.store().desugaredTypeId(fc) == reg.store().desugaredTypeId(tp);
}

/// Константность pointee: источник — ссылочный вид с pointee-const (`shared<const T>`/`ptr<const T>`),
/// цель — ссылочный вид БЕЗ pointee-const. Снятие const запрещено (C++-правило, безопасность);
/// обратное (`T` → `const T`) допустимо. Позиции конверсии проверяют ЭТОТ предикат и печатают
/// диагностику с ОБОИМИ квалифицированными типами (поэтому не входит в `refConversionRule`: иначе
/// кандидат отбрасывается ранжированием и теряется адресная диагностика).
[[nodiscard]] inline bool hasPointeeConstDrop(const TypeReadModel& reg, TypeId from, TypeId to) {
    const TypeId fc = reg.store().desugaredTypeId(from);
    const TypeId tc = reg.store().desugaredTypeId(to);
    if (typeRefOf(fc).has_value() && typeRefOf(tc).has_value()) {
        return hasPointeeConstFlag(getTypeKind(fc)) && !hasPointeeConstFlag(getTypeKind(tc));
    }
    // Optional<T> передаёт правило на вложенный тип (`Optional<shared<const T>>` → `Optional<shared<T>>`).
    if (isOptionalInstanceType(fc, reg) && isOptionalInstanceType(tc, reg)) {
        const auto* fromOpt = reg.store().getTypeDataAs<NativeTemplateTypeData>(fc);
        const auto* toOpt = reg.store().getTypeDataAs<NativeTemplateTypeData>(tc);
        if (fromOpt != nullptr && toOpt != nullptr && fromOpt->args.size() == 1 && toOpt->args.size() == 1) {
            return hasPointeeConstDrop(reg, fromOpt->args[0], toOpt->args[0]);
        }
    }
    return false;
}

/// Вердикт конверсии `from -> to` в позиции значения (ячейка таблицы `RefType × операция`).
[[nodiscard]] inline RefOperationRule refConversionRule(const TypeReadModel& reg, TypeId from, TypeId to) {
    const TypeId fc = reg.store().desugaredTypeId(from);
    const TypeId tc = reg.store().desugaredTypeId(to);
    const std::optional<RefType> fk = typeRefOf(fc);
    const std::optional<RefType> tk = typeRefOf(tc);
    if (!fk.has_value() && !tk.has_value()) {
        return {true, RefOpDiagnostic::kNone, RefOpLowering::kNone};
    }
    if (tk.has_value() && isRefValueWrapConversion(reg, fc, tc)) {
        const RefOperationRule rule = refOperationRule(*tk, RefOperation::kWrapFromValue);
        return {rule.allowed, rule.diagnostic, rule.lowering};
    }
    if (!tk.has_value()) {
        const RefOperationRule rule = refOperationRule(*fk, RefOperation::kCopyToValue);
        return {rule.allowed, rule.diagnostic, rule.lowering};
    }
    // Значение ссылки `T&` (C++-семантика: ссылка даёт lvalue pointee) копируется в цель,
    // совпадающую с её pointee `T` (в т.ч. когда `T` сам ссылочный вид: `ref<shared<T>>` → `shared<T>`).
    {
        const RefOperationRule fromCopy = refOperationRule(fk, RefOperation::kCopyToValue);
        const TypeId fp = reg.store().getPointeeType(fc);
        if (fromCopy.allowed && fp != INVALID_TYPE_ID && reg.store().desugaredTypeId(fp) == tc) {
            // Копия значения `unique` запрещена (move-only, как и для вида `unique`).
            if (referenceContractOf(*tk).has(kCapMoveOnly)) {
                return {false, RefOpDiagnostic::kCopyUnique, RefOpLowering::kNone};
            }
            return {true, RefOpDiagnostic::kNone, RefOpLowering::kNone};
        }
    }
    // Обе стороны — ссылочные виды (либо значение к ссылке без оборачивания: несовместимо).
    const ReferenceContract fromContract = fk.has_value() ? referenceContractOf(*fk) : valueReferenceContract();
    const ReferenceContract toContract = referenceContractOf(*tk);
    if (fromContract.has(kCapView) != toContract.has(kCapView)) {
        return {false, RefOpDiagnostic::kMixNativeSmart, RefOpLowering::kNone};
    }
    const RefAxis fromAxis = fk.has_value() ? refAxisOf(*fk) : RefAxis::Value;
    if (fromAxis != refAxisOf(*tk)) {
        return {false, RefOpDiagnostic::kOwnershipMismatch, RefOpLowering::kNone};
    }
    if (fromContract.ownership == RefOwnership::kWeak && toContract.ownership == RefOwnership::kShared) {
        return {false, RefOpDiagnostic::kWeakToShared, RefOpLowering::kNone};
    }
    if (fromContract.ownership == RefOwnership::kShared && toContract.ownership == RefOwnership::kWeak) {
        // Weak создаётся ЯВНО оператором `&? shared`; неявное понижение скрывает намерение.
        return {false, RefOpDiagnostic::kWeakFromShared, RefOpLowering::kNone};
    }
    if (fromContract.ownership == RefOwnership::kUnique) {
        return {false, RefOpDiagnostic::kCopyUnique, RefOpLowering::kNone};
    }
    // Разный эффективный замок (политика/impl одной оси shared/weak) — разные типы: конверсия
    // запрещена (fail-closed, один control block/замок на объект).
    if (effectiveLockOf(reg.store(), fc) != effectiveLockOf(reg.store(), tc)) {
        return {false, RefOpDiagnostic::kLockMismatch, RefOpLowering::kNone};
    }
    // Константность pointee (снятие const) проверяется в позициях конверсии через `hasPointeeConstDrop`
    // (семантика выдаёт адресную диагностику с квалифицированными типами; здесь правило не дублируется).
    const TypeId fp = reg.store().getPointeeType(fc);
    const TypeId tp = reg.store().getPointeeType(tc);
    if (fp != INVALID_TYPE_ID && tp != INVALID_TYPE_ID && reg.store().desugaredTypeId(fp) != reg.store().desugaredTypeId(tp) &&
        !isCovariantRefConversion(reg, fc, tc)) {
        return {false, RefOpDiagnostic::kPointeeMismatch, RefOpLowering::kNone};
    }
    return {true, RefOpDiagnostic::kNone, RefOpLowering::kNone};
}

} // namespace trust
