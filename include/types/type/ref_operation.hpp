#pragma once

// ЕДИНЫЙ владелец контракта операций ссылочного вида (R64): таблица `RefType × операция`.
// Потребители читают решение через именованные аксессоры этой таблицы (`refOperationRule`,
// `refOpAllowed`, `refConversionRule`), а не через собственные перечни допустимых видов.
//
// Диагностические ключи ячеек НЕЙТРАЛЬНЫ (types не зависит от semantic): семантика переводит их
// в свои `ErrorId` единственным маппингом (`semantic/typer/ref_op_diag.hpp`).
//
// Отсутствие ячейки для пары `(RefType, операция)` — внутренняя ошибка (FAULT), а не тихий
// «запрет»: таблица обязана быть полной (проверка — unit-тест `ref_operation_test.cpp`).

#include "types/typekind.hpp"
#include "utils/error.hpp"

#include <cstdint>
#include <string_view>

namespace trust {

/// Операция над ссылочным видом (R64).
enum class RefOperation : std::uint8_t {
    kDeref,           ///< `*ref` / `*^ref`
    kCopyToValue,     ///< копия ref-значения в value
    kBindMutableRef,  ///< привязка не-const ссылки/заимствования
    kWriteThrough,    ///< запись через ссылку/цель (`*ref = v`, `ref.field = v`)
    kReset,           ///< сброс `x = _`
    kAddressOfLvalue, ///< взятие адреса/заём значения (`& expr`)
    kObserveWeak,     ///< создание weak-наблюдателя из shared (`&? expr`)
    kMemberAccess,    ///< доступ к члену без разыменования (`ref.member`, `ref.method()`)
    kCovariantUpcast, ///< ковариантный upcast (`shared<D>`→`shared<B>`, `ptr<D>`→`ptr<B>`)
    kInitTracking,    ///< DA: сброс `= _` сохраняет место инициализированным
    kExpiredCatch,    ///< extension point: пустая/истёкшая ссылка — проверяемая runtime-ошибка (языковой поверхности нет)
    kWrapFromValue,   ///< создание ссылки из значения (инициализация владеющей обёртки)
};

/// Нейтральный диагностический ключ ячейки таблицы.
enum class RefOpDiagnostic : std::uint8_t {
    kNone = 0,
    kNotApplicable, ///< операция не относится к этому виду (предикат/extension point; диагностика не выводится)
    kDerefNotReference,
    kCopyRefToValue,
    kCopyUnique,
    kBindMutableRef,
    kBindMutableRefToConst,
    kWeakFromValue,
    kWeakFromShared,
    kWeakRequiresShared,
    kWeakToShared,
    kMixNativeSmart,
    kOwnershipMismatch,
    kLockMismatch,
    kPointeeMismatch,
    kNativeRefDeref,
    kReferenceMember,
    kWriteNotAllowed,
};

/// Вид понижения, которое ячейка предписывает (семантика материализует его на узле).
/// Значение `kNone` — ячейка не задаёт lowering (операция только разрешает/запрещает действие).
enum class RefOpLowering : std::uint8_t {
    kNone = 0,
    kDirect,          ///< deref `ptr` → pointee: `trust::checked_deref(...)`
    kPtrPtrDeref,     ///< deref `ptrptr` → `ptr`: `trust::checked_deref(...)` (перегрузка)
    kStaticUnique,    ///< deref `unique`: `(u.get())` / `checked_deref(u.get())` по deleter'у
    kSharedLocked,    ///< deref `shared`: `*(ref.lock())` / `lock_const()`
    kWeakUpgrade,     ///< deref `weak`: upgrade → shared
    kReferenceDirect, ///< deref `dependent`: сам операнд
    kResetHandle,     ///< `.reset()` (shared/weak/unique)
    kMakeWeak,        ///< `&? shared` → weak
    kMakeDependent,   ///< `& expr` → зависимый заём `dependent` (C++ `T&`)
};

struct RefOperationRule {
    bool allowed;
    RefOpDiagnostic diagnostic;
    RefOpLowering lowering;
};

/// Имя операции (для диагностики FAULT/тестов).
[[nodiscard]] inline std::string_view refOperationName(RefOperation op) {
    switch (op) {
    case RefOperation::kDeref:
        return "deref";
    case RefOperation::kCopyToValue:
        return "copy-to-value";
    case RefOperation::kBindMutableRef:
        return "bind-mutable-ref";
    case RefOperation::kWriteThrough:
        return "write-through";
    case RefOperation::kReset:
        return "reset";
    case RefOperation::kAddressOfLvalue:
        return "address-of-lvalue";
    case RefOperation::kObserveWeak:
        return "observe-weak";
    case RefOperation::kMemberAccess:
        return "member-access";
    case RefOperation::kCovariantUpcast:
        return "covariant-upcast";
    case RefOperation::kInitTracking:
        return "init-tracking";
    case RefOperation::kExpiredCatch:
        return "expired-catch";
    case RefOperation::kWrapFromValue:
        return "wrap-from-value";
    }
    FAULT("unknown RefOperation value {}", static_cast<int>(op));
}

// X-macro: полная таблица `RefType × RefOperation`.
//   X(kind, operation, allowed, diagnostic, lowering)
#define TRUST_REF_OPERATION_TABLE(X)                                \
    /* --- kDeref --- */                                            \
    X(kValue, kDeref, false, kDerefNotReference, kNone)             \
    X(kShared, kDeref, true, kNone, kSharedLocked)                  \
    X(kWeak, kDeref, true, kNone, kWeakUpgrade)                     \
    X(kUnique, kDeref, true, kNone, kStaticUnique)                  \
    X(kPtr, kDeref, true, kNone, kDirect)                           \
    X(kMptr, kDeref, false, kDerefNotReference, kNone)              \
    X(kRef, kDeref, false, kNativeRefDeref, kNone)                  \
    X(kRref, kDeref, false, kDerefNotReference, kNone)              \
    X(kPtrPtr, kDeref, true, kNone, kPtrPtrDeref)                   \
    X(kLocker, kDeref, false, kDerefNotReference, kNone)            \
    X(kDependent, kDeref, true, kNone, kReferenceDirect)            \
    /* --- kCopyToValue --- */                                      \
    X(kValue, kCopyToValue, true, kNone, kNone)                     \
    X(kShared, kCopyToValue, false, kCopyRefToValue, kNone)         \
    X(kWeak, kCopyToValue, false, kCopyRefToValue, kNone)           \
    X(kUnique, kCopyToValue, false, kCopyRefToValue, kNone)         \
    X(kPtr, kCopyToValue, false, kCopyRefToValue, kNone)            \
    X(kMptr, kCopyToValue, false, kCopyRefToValue, kNone)           \
    X(kRef, kCopyToValue, true, kNone, kNone)                       \
    X(kRref, kCopyToValue, false, kCopyRefToValue, kNone)           \
    X(kPtrPtr, kCopyToValue, false, kCopyRefToValue, kNone)         \
    X(kLocker, kCopyToValue, false, kCopyRefToValue, kNone)         \
    X(kDependent, kCopyToValue, true, kNone, kNone)                 \
    /* --- kBindMutableRef --- */                                   \
    X(kValue, kBindMutableRef, true, kNone, kNone)                  \
    X(kShared, kBindMutableRef, true, kNone, kNone)                 \
    X(kWeak, kBindMutableRef, true, kNone, kNone)                   \
    X(kUnique, kBindMutableRef, false, kBindMutableRef, kNone)      \
    X(kPtr, kBindMutableRef, true, kNone, kNone)                    \
    X(kMptr, kBindMutableRef, true, kNone, kNone)                   \
    X(kRef, kBindMutableRef, true, kNone, kNone)                    \
    X(kRref, kBindMutableRef, true, kNone, kNone)                   \
    X(kPtrPtr, kBindMutableRef, true, kNone, kNone)                 \
    X(kLocker, kBindMutableRef, true, kNone, kNone)                 \
    X(kDependent, kBindMutableRef, true, kNone, kNone)              \
    /* --- kWriteThrough --- */                                     \
    X(kValue, kWriteThrough, true, kNone, kNone)                    \
    X(kShared, kWriteThrough, true, kNone, kNone)                   \
    X(kWeak, kWriteThrough, true, kNone, kNone)                     \
    X(kUnique, kWriteThrough, true, kNone, kNone)                   \
    X(kPtr, kWriteThrough, true, kNone, kNone)                      \
    X(kMptr, kWriteThrough, false, kWriteNotAllowed, kNone)         \
    X(kRef, kWriteThrough, true, kNone, kNone)                      \
    X(kRref, kWriteThrough, true, kNone, kNone)                     \
    X(kPtrPtr, kWriteThrough, true, kNone, kNone)                   \
    X(kLocker, kWriteThrough, true, kNone, kNone)                   \
    X(kDependent, kWriteThrough, true, kNone, kNone)                \
    /* --- kReset --- */                                            \
    X(kValue, kReset, true, kNone, kNone)                           \
    X(kShared, kReset, true, kNone, kResetHandle)                   \
    X(kWeak, kReset, true, kNone, kResetHandle)                     \
    X(kUnique, kReset, true, kNone, kResetHandle)                   \
    X(kPtr, kReset, true, kNone, kNone)                             \
    X(kMptr, kReset, true, kNone, kNone)                            \
    X(kRef, kReset, true, kNone, kNone)                             \
    X(kRref, kReset, true, kNone, kNone)                            \
    X(kPtrPtr, kReset, true, kNone, kNone)                          \
    X(kLocker, kReset, true, kNone, kNone)                          \
    X(kDependent, kReset, true, kNone, kNone)                       \
    /* --- kAddressOfLvalue --- */                                  \
    X(kValue, kAddressOfLvalue, true, kNone, kMakeDependent)        \
    X(kShared, kAddressOfLvalue, true, kNone, kMakeDependent)       \
    X(kWeak, kAddressOfLvalue, true, kNone, kMakeDependent)         \
    X(kUnique, kAddressOfLvalue, false, kBindMutableRef, kNone)     \
    X(kPtr, kAddressOfLvalue, true, kNone, kMakeDependent)          \
    X(kMptr, kAddressOfLvalue, true, kNone, kMakeDependent)         \
    X(kRef, kAddressOfLvalue, true, kNone, kMakeDependent)          \
    X(kRref, kAddressOfLvalue, true, kNone, kMakeDependent)         \
    X(kPtrPtr, kAddressOfLvalue, true, kNone, kMakeDependent)       \
    X(kLocker, kAddressOfLvalue, true, kNone, kMakeDependent)       \
    X(kDependent, kAddressOfLvalue, true, kNone, kMakeDependent)    \
    /* --- kObserveWeak --- */                                      \
    X(kValue, kObserveWeak, false, kWeakRequiresShared, kNone)      \
    X(kShared, kObserveWeak, true, kNone, kMakeWeak)                \
    X(kWeak, kObserveWeak, false, kWeakRequiresShared, kNone)       \
    X(kUnique, kObserveWeak, false, kWeakRequiresShared, kNone)     \
    X(kPtr, kObserveWeak, false, kWeakRequiresShared, kNone)        \
    X(kMptr, kObserveWeak, false, kWeakRequiresShared, kNone)       \
    X(kRef, kObserveWeak, false, kWeakRequiresShared, kNone)        \
    X(kRref, kObserveWeak, false, kWeakRequiresShared, kNone)       \
    X(kPtrPtr, kObserveWeak, false, kWeakRequiresShared, kNone)     \
    X(kLocker, kObserveWeak, false, kWeakRequiresShared, kNone)     \
    X(kDependent, kObserveWeak, false, kWeakRequiresShared, kNone)  \
    /* --- kMemberAccess --- */                                     \
    X(kValue, kMemberAccess, true, kNone, kNone)                    \
    X(kShared, kMemberAccess, false, kReferenceMember, kNone)       \
    X(kWeak, kMemberAccess, false, kReferenceMember, kNone)         \
    X(kUnique, kMemberAccess, false, kReferenceMember, kNone)       \
    X(kPtr, kMemberAccess, false, kReferenceMember, kNone)          \
    X(kMptr, kMemberAccess, true, kNone, kNone)                     \
    X(kRef, kMemberAccess, true, kNone, kNone)                      \
    X(kRref, kMemberAccess, true, kNone, kNone)                     \
    X(kPtrPtr, kMemberAccess, false, kReferenceMember, kNone)       \
    X(kLocker, kMemberAccess, false, kReferenceMember, kNone)       \
    X(kDependent, kMemberAccess, true, kNone, kNone)                \
    /* --- kCovariantUpcast --- */                                  \
    X(kValue, kCovariantUpcast, false, kPointeeMismatch, kNone)     \
    X(kShared, kCovariantUpcast, true, kNone, kNone)                \
    X(kWeak, kCovariantUpcast, true, kNone, kNone)                  \
    X(kUnique, kCovariantUpcast, false, kPointeeMismatch, kNone)    \
    X(kPtr, kCovariantUpcast, true, kNone, kNone)                   \
    X(kMptr, kCovariantUpcast, false, kPointeeMismatch, kNone)      \
    X(kRef, kCovariantUpcast, false, kPointeeMismatch, kNone)       \
    X(kRref, kCovariantUpcast, false, kPointeeMismatch, kNone)      \
    X(kPtrPtr, kCovariantUpcast, false, kPointeeMismatch, kNone)    \
    X(kLocker, kCovariantUpcast, false, kPointeeMismatch, kNone)    \
    X(kDependent, kCovariantUpcast, false, kPointeeMismatch, kNone) \
    /* --- kInitTracking --- */                                     \
    X(kValue, kInitTracking, false, kNotApplicable, kNone)          \
    X(kShared, kInitTracking, true, kNone, kNone)                   \
    X(kWeak, kInitTracking, true, kNone, kNone)                     \
    X(kUnique, kInitTracking, true, kNone, kNone)                   \
    X(kPtr, kInitTracking, false, kNotApplicable, kNone)            \
    X(kMptr, kInitTracking, false, kNotApplicable, kNone)           \
    X(kRef, kInitTracking, false, kNotApplicable, kNone)            \
    X(kRref, kInitTracking, false, kNotApplicable, kNone)           \
    X(kPtrPtr, kInitTracking, false, kNotApplicable, kNone)         \
    X(kLocker, kInitTracking, false, kNotApplicable, kNone)         \
    X(kDependent, kInitTracking, false, kNotApplicable, kNone)      \
    /* --- kExpiredCatch --- */                                     \
    X(kValue, kExpiredCatch, false, kNotApplicable, kNone)          \
    X(kShared, kExpiredCatch, true, kNone, kNone)                   \
    X(kWeak, kExpiredCatch, true, kNone, kNone)                     \
    X(kUnique, kExpiredCatch, true, kNone, kNone)                   \
    X(kPtr, kExpiredCatch, true, kNone, kNone)                      \
    X(kMptr, kExpiredCatch, false, kNotApplicable, kNone)           \
    X(kRef, kExpiredCatch, false, kNotApplicable, kNone)            \
    X(kRref, kExpiredCatch, false, kNotApplicable, kNone)           \
    X(kPtrPtr, kExpiredCatch, true, kNone, kNone)                   \
    X(kLocker, kExpiredCatch, false, kNotApplicable, kNone)         \
    X(kDependent, kExpiredCatch, false, kNotApplicable, kNone)      \
    /* --- kWrapFromValue --- */                                    \
    X(kValue, kWrapFromValue, true, kNone, kNone)                   \
    X(kShared, kWrapFromValue, true, kNone, kNone)                  \
    X(kWeak, kWrapFromValue, false, kWeakFromValue, kNone)          \
    X(kUnique, kWrapFromValue, true, kNone, kNone)                  \
    X(kPtr, kWrapFromValue, true, kNone, kNone)                     \
    X(kMptr, kWrapFromValue, true, kNone, kNone)                    \
    X(kRef, kWrapFromValue, true, kNone, kNone)                     \
    X(kRref, kWrapFromValue, true, kNone, kNone)                    \
    X(kPtrPtr, kWrapFromValue, true, kNone, kNone)                  \
    X(kLocker, kWrapFromValue, true, kNone, kNone)                  \
    X(kDependent, kWrapFromValue, true, kNone, kNone)

struct RefOperationEntry {
    RefType kind;
    RefOperation op;
    RefOperationRule rule;
};

inline constexpr RefOperationEntry kRefOperationTable[] = {
#define TRUST_REF_OPERATION_GEN_ENTRY(kind, op, allowed, diag, lowering) \
    {RefType::kind, RefOperation::op, RefOperationRule{allowed, RefOpDiagnostic::diag, RefOpLowering::lowering}},
    TRUST_REF_OPERATION_TABLE(TRUST_REF_OPERATION_GEN_ENTRY)
#undef TRUST_REF_OPERATION_GEN_ENTRY
};

/// Ячейка таблицы. Отсутствие ячейки — FAULT (fail-closed; полнота проверяется тестом).
[[nodiscard]] inline RefOperationRule refOperationRule(RefType kind, RefOperation op) {
    for (const RefOperationEntry& entry : kRefOperationTable) {
        if (entry.kind == kind && entry.op == op) {
            return entry.rule;
        }
    }
    FAULT("ref operation table has no cell for RefType {} × operation {}", refTypeName(kind), refOperationName(op));
}

[[nodiscard]] inline bool refOpAllowed(RefType kind, RefOperation op) {
    return refOperationRule(kind, op).allowed;
}

} // namespace trust
