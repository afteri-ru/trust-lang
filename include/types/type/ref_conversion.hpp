#pragma once

// ЕДИНЫЙ вход правила конверсии в позиции (R64): аргумент функции/конструктора, инициализация,
// присваивание, возврат, поле, элемент. Решение читается из таблицы `RefType × операция`
// (`types/type/ref_operation.hpp`) и владельца подтипа/ковариантности (`types/type_subtype.hpp`).
// Семантика только переводит диагностический ключ в `ErrorId` и печатает сообщение.

#include "types/type/ref_operation.hpp"
#include "types/type_subtype.hpp"
#include "types/type_id.hpp"
#include "types/type_read.hpp"

namespace trust {

/// Инициализация ссылочной обёртки ЗНАЧЕНИЕМ её pointee: value-источник либо (для вложенной
/// ссылки) источник, совпадающий с pointee. `unique` не копируется (move-only), поэтому его
/// значение не оборачивается неявно в другую обёртку.
[[nodiscard]] inline bool isRefValueWrapConversion(const TypeReadModel& reg, TypeId from, TypeId to) {
    const TypeId fc = reg.store().desugaredTypeId(from);
    const TypeId tc = reg.store().desugaredTypeId(to);
    const RefType tk = typeRefOf(tc);
    if (tk == RefType::kValue) {
        return false;
    }
    const RefType fk = typeRefOf(fc);
    if (fk == RefType::kValue) {
        return true;
    }
    if (!isSmartRefKind(tk) || fk == RefType::kUnique) {
        return false;
    }
    const TypeId tp = reg.store().getPointeeType(tc);
    return tp != INVALID_TYPE_ID && reg.store().desugaredTypeId(fc) == reg.store().desugaredTypeId(tp);
}

/// Вердикт конверсии `from -> to` в позиции значения (ячейка таблицы `RefType × операция`).
[[nodiscard]] inline RefOperationRule refConversionRule(const TypeReadModel& reg, TypeId from, TypeId to) {
    const TypeId fc = reg.store().desugaredTypeId(from);
    const TypeId tc = reg.store().desugaredTypeId(to);
    const RefType fk = typeRefOf(fc);
    const RefType tk = typeRefOf(tc);
    if (fk == RefType::kValue && tk == RefType::kValue) {
        return {true, RefOpDiagnostic::kNone, RefOpLowering::kNone};
    }
    if (isRefValueWrapConversion(reg, fc, tc)) {
        const RefOperationRule rule = refOperationRule(tk, RefOperation::kWrapFromValue);
        return {rule.allowed, rule.diagnostic, rule.lowering};
    }
    if (tk == RefType::kValue) {
        const RefOperationRule rule = refOperationRule(fk, RefOperation::kCopyToValue);
        return {rule.allowed, rule.diagnostic, rule.lowering};
    }
    // Обе стороны — ссылочные виды.
    if (isViewRefKind(fk) != isViewRefKind(tk)) {
        return {false, RefOpDiagnostic::kMixNativeSmart, RefOpLowering::kNone};
    }
    if (refAxisOf(fk) != refAxisOf(tk)) {
        return {false, RefOpDiagnostic::kOwnershipMismatch, RefOpLowering::kNone};
    }
    if (fk == RefType::kWeak && tk == RefType::kShared) {
        return {false, RefOpDiagnostic::kWeakToShared, RefOpLowering::kNone};
    }
    if (fk == RefType::kShared && tk == RefType::kWeak) {
        // Weak создаётся ЯВНО оператором `&? shared`; неявное понижение скрывает намерение.
        return {false, RefOpDiagnostic::kWeakFromShared, RefOpLowering::kNone};
    }
    if (refAxisOf(fk) == RefAxis::Unique) {
        return {false, RefOpDiagnostic::kCopyUnique, RefOpLowering::kNone};
    }
    // Разный эффективный замок (политика/impl одной оси shared/weak) — разные типы: конверсия
    // запрещена (fail-closed, один control block/замок на объект).
    if (effectiveLockOf(reg.store(), fc) != effectiveLockOf(reg.store(), tc)) {
        return {false, RefOpDiagnostic::kLockMismatch, RefOpLowering::kNone};
    }
    const TypeId fp = reg.store().getPointeeType(fc);
    const TypeId tp = reg.store().getPointeeType(tc);
    if (fp != INVALID_TYPE_ID && tp != INVALID_TYPE_ID && reg.store().desugaredTypeId(fp) != reg.store().desugaredTypeId(tp) &&
        !isCovariantRefConversion(reg, fc, tc)) {
        return {false, RefOpDiagnostic::kPointeeMismatch, RefOpLowering::kNone};
    }
    return {true, RefOpDiagnostic::kNone, RefOpLowering::kNone};
}

} // namespace trust
