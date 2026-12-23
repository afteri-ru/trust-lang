#pragma once

// ЕДИНЫЙ владелец контракта операций ссылочного вида ([reference.operation-contract]): таблица `RefType × операция`.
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

#include <array>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <optional>
#include <string_view>

namespace trust {

// X-macro: единый перечень операций над ссылочным видом ([reference.operation-contract]). Значение enum, порядок,
// имена для диагностики и тестовый обход строятся отсюда — второй перечень запрещён.
//   X(kind, name)
#define TRUST_REF_OPERATION_TYPES(X)         \
    X(kDeref, "deref")                       \
    X(kCopyToValue, "copy-to-value")         \
    X(kBindMutableRef, "bind-mutable-ref")   \
    X(kWriteThrough, "write-through")        \
    X(kReset, "reset")                       \
    X(kAddressOfLvalue, "address-of-lvalue") \
    X(kObserveWeak, "observe-weak")          \
    X(kMemberAccess, "member-access")        \
    X(kCovariantUpcast, "covariant-upcast")  \
    X(kInitTracking, "init-tracking")        \
    X(kExpiredCatch, "expired-catch")        \
    X(kWrapFromValue, "wrap-from-value")     \
    X(kIdentityEq, "identity-eq")            \
    X(kPromote, "promote")                   \
    X(kDemote, "demote")                     \
    X(kSubscript, "subscript")               \
    X(kDowncast, "downcast")                 \
    X(kMatchBind, "match-bind")

/// Операция над ссылочным видом ([reference.operation-contract]).
enum class RefOperation : std::uint8_t {
#define TRUST_REF_OPERATION_ENUM(kind, name) kind,
    TRUST_REF_OPERATION_TYPES(TRUST_REF_OPERATION_ENUM)
#undef TRUST_REF_OPERATION_ENUM
};

inline constexpr std::string_view kRefOperationNames[] = {
#define TRUST_REF_OPERATION_NAME(kind, name) name,
    TRUST_REF_OPERATION_TYPES(TRUST_REF_OPERATION_NAME)
#undef TRUST_REF_OPERATION_NAME
};

inline constexpr std::size_t kRefOperationCount = sizeof(kRefOperationNames) / sizeof(kRefOperationNames[0]);

/// Нейтральный диагностический ключ ячейки таблицы.
enum class RefOpDiagnostic : std::uint8_t {
    kNone = 0,
    kNotApplicable, ///< операция не относится к этому виду (предикат/extension point; диагностика не выводится)
    kDerefNotReference,
    kCopyRefToValue,
    kCopyUnique,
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
    kPromoteRequiresUnique, ///< promote применим только к `unique`
    kDemoteRequiresShared,  ///< demote применим только к `shared`
    kMatchBindUnsupported,  ///< match-binding не поддержан для этого вида ссылки
};

/// Вид понижения, которое ячейка предписывает (семантика материализует его на узле).
/// Значение `kNone` — ячейка не задаёт lowering (операция только разрешает/запрещает действие).
enum class RefOpLowering : std::uint8_t {
    kNone = 0,
    kDirect,         ///< deref `ptr` → pointee: `trust::checked_deref(...)`
    kUniqueDirect,   ///< deref `unique`: `trust::checked_deref(u.get())`
    kSharedLocked,   ///< deref `shared`: `*(trust::lock(ref))` / `trust::lock_const(ref)`
    kWeakUpgrade,    ///< deref `weak`: upgrade → shared
    kResetHandle,    ///< `.reset()` (shared/weak/unique)
    kMakeWeak,       ///< `&? shared` → weak
    kMakeReference,  ///< `& expr` → ссылка `ref` (C++ `T&`)
    kDowncastShared, ///< downcast результата-`shared`: `shared_downcast`/`shared_upcast`
    kDowncastWeak,   ///< downcast результата-`weak`: upgrade + `weak_downcast`
    kDowncastPtr,    ///< downcast результата-`ptr`: `dynamic_cast<T*>`
    kDowncastValue,  ///< downcast значения (результат без вида ссылки): `dynamic_cast<T&>` → значение `T`
    kBindRef,        ///< match-биндинг значения/ref-вида: `const T& x = _match`
    kBindPtr,        ///< match-биндинг `ptr<T>`: `dynamic_cast` / `*p`
    kBindShared,     ///< match-биндинг `shared<T>`: `(dynamic_)pointer_cast`
};

struct RefOperationRule {
    bool allowed;
    RefOpDiagnostic diagnostic;
    RefOpLowering lowering;
};

/// Имя операции (для диагностики FAULT/тестов).
[[nodiscard]] inline std::string_view refOperationName(RefOperation op) {
    const auto index = static_cast<std::size_t>(op);
    if (index < kRefOperationCount) {
        return kRefOperationNames[index];
    }
    FAULT("unknown RefOperation value {}", static_cast<int>(op));
}

// X-macro: таблица `RefType × RefOperation` для 7 видов ссылки.
//   X(kind, operation, allowed, diagnostic, lowering)
// Таблица типа-ЗНАЧЕНИЯ (отсутствие вида) — отдельная строка ниже; оба перечня входят в
// ЕДИНУЮ таблицу ячеек kRefOperationTable (8 строк: value + 7 видов).
#define TRUST_REF_OPERATION_TABLE(X)                                                                                 \
    /* --- kDeref --- */                                                                                             \
    X(kShared, kDeref, true, kNone, kSharedLocked)                                                                   \
    X(kWeak, kDeref, true, kNone, kWeakUpgrade)                                                                      \
    X(kUnique, kDeref, true, kNone, kUniqueDirect)                                                                   \
    X(kPtr, kDeref, true, kNone, kDirect)                                                                            \
    X(kMptr, kDeref, false, kDerefNotReference, kNone)                                                               \
    X(kRef, kDeref, false, kNativeRefDeref, kNone)                                                                   \
    X(kRref, kDeref, false, kDerefNotReference, kNone)                                                               \
    /* --- kCopyToValue --- */                                                                                       \
    X(kShared, kCopyToValue, false, kCopyRefToValue, kNone)                                                          \
    X(kWeak, kCopyToValue, false, kCopyRefToValue, kNone)                                                            \
    X(kUnique, kCopyToValue, false, kCopyRefToValue, kNone)                                                          \
    X(kPtr, kCopyToValue, false, kCopyRefToValue, kNone)                                                             \
    X(kMptr, kCopyToValue, false, kCopyRefToValue, kNone)                                                            \
    X(kRef, kCopyToValue, true, kNone, kNone)                                                                        \
    X(kRref, kCopyToValue, false, kCopyRefToValue, kNone)                                                            \
    /* --- kBindMutableRef --- */                                                                                    \
    X(kShared, kBindMutableRef, true, kNone, kNone)                                                                  \
    X(kWeak, kBindMutableRef, true, kNone, kNone)                                                                    \
    X(kUnique, kBindMutableRef, true, kNone, kNone)                                                                  \
    X(kPtr, kBindMutableRef, true, kNone, kNone)                                                                     \
    X(kMptr, kBindMutableRef, true, kNone, kNone)                                                                    \
    X(kRef, kBindMutableRef, true, kNone, kNone)                                                                     \
    X(kRref, kBindMutableRef, true, kNone, kNone)                                                                    \
    /* --- kWriteThrough --- */                                                                                      \
    X(kShared, kWriteThrough, true, kNone, kNone)                                                                    \
    X(kWeak, kWriteThrough, true, kNone, kNone)                                                                      \
    X(kUnique, kWriteThrough, true, kNone, kNone)                                                                    \
    X(kPtr, kWriteThrough, true, kNone, kNone)                                                                       \
    X(kMptr, kWriteThrough, false, kWriteNotAllowed, kNone)                                                          \
    X(kRef, kWriteThrough, true, kNone, kNone)                                                                       \
    X(kRref, kWriteThrough, true, kNone, kNone)                                                                      \
    /* --- kReset --- */                                                                                             \
    X(kShared, kReset, true, kNone, kResetHandle)                                                                    \
    X(kWeak, kReset, true, kNone, kResetHandle)                                                                      \
    X(kUnique, kReset, true, kNone, kResetHandle)                                                                    \
    X(kPtr, kReset, true, kNone, kNone)                                                                              \
    X(kMptr, kReset, true, kNone, kNone)                                                                             \
    X(kRef, kReset, true, kNone, kNone)                                                                              \
    X(kRref, kReset, true, kNone, kNone)                                                                             \
    /* --- kAddressOfLvalue --- */                                                                                   \
    X(kShared, kAddressOfLvalue, true, kNone, kMakeReference)                                                        \
    X(kWeak, kAddressOfLvalue, true, kNone, kMakeReference)                                                          \
    X(kUnique, kAddressOfLvalue, true, kNone, kMakeReference)                                                        \
    X(kPtr, kAddressOfLvalue, true, kNone, kMakeReference)                                                           \
    X(kMptr, kAddressOfLvalue, true, kNone, kMakeReference)                                                          \
    X(kRef, kAddressOfLvalue, true, kNone, kMakeReference)                                                           \
    X(kRref, kAddressOfLvalue, true, kNone, kMakeReference)                                                          \
    /* --- kObserveWeak --- */                                                                                       \
    X(kShared, kObserveWeak, true, kNone, kMakeWeak)                                                                 \
    X(kWeak, kObserveWeak, false, kWeakRequiresShared, kNone)                                                        \
    X(kUnique, kObserveWeak, false, kWeakRequiresShared, kNone)                                                      \
    X(kPtr, kObserveWeak, false, kWeakRequiresShared, kNone)                                                         \
    X(kMptr, kObserveWeak, false, kWeakRequiresShared, kNone)                                                        \
    X(kRef, kObserveWeak, false, kWeakRequiresShared, kNone)                                                         \
    X(kRref, kObserveWeak, false, kWeakRequiresShared, kNone)                                                        \
    /* --- kMemberAccess --- */                                                                                      \
    X(kShared, kMemberAccess, false, kReferenceMember, kNone)                                                        \
    X(kWeak, kMemberAccess, false, kReferenceMember, kNone)                                                          \
    X(kUnique, kMemberAccess, false, kReferenceMember, kNone)                                                        \
    X(kPtr, kMemberAccess, false, kReferenceMember, kNone)                                                           \
    X(kMptr, kMemberAccess, true, kNone, kNone)                                                                      \
    X(kRef, kMemberAccess, true, kNone, kNone)                                                                       \
    X(kRref, kMemberAccess, true, kNone, kNone)                                                                      \
    /* --- kCovariantUpcast --- */                                                                                   \
    X(kShared, kCovariantUpcast, true, kNone, kNone)                                                                 \
    X(kWeak, kCovariantUpcast, true, kNone, kNone)                                                                   \
    X(kUnique, kCovariantUpcast, false, kPointeeMismatch, kNone)                                                     \
    X(kPtr, kCovariantUpcast, true, kNone, kNone)                                                                    \
    X(kMptr, kCovariantUpcast, false, kPointeeMismatch, kNone)                                                       \
    X(kRef, kCovariantUpcast, false, kPointeeMismatch, kNone)                                                        \
    X(kRref, kCovariantUpcast, false, kPointeeMismatch, kNone)                                                       \
    /* --- kInitTracking --- */                                                                                      \
    X(kShared, kInitTracking, true, kNone, kNone)                                                                    \
    X(kWeak, kInitTracking, true, kNone, kNone)                                                                      \
    X(kUnique, kInitTracking, true, kNone, kNone)                                                                    \
    X(kPtr, kInitTracking, false, kNotApplicable, kNone)                                                             \
    X(kMptr, kInitTracking, false, kNotApplicable, kNone)                                                            \
    X(kRef, kInitTracking, false, kNotApplicable, kNone)                                                             \
    X(kRref, kInitTracking, false, kNotApplicable, kNone)                                                            \
    /* --- kExpiredCatch --- */                                                                                      \
    X(kShared, kExpiredCatch, true, kNone, kNone)                                                                    \
    X(kWeak, kExpiredCatch, true, kNone, kNone)                                                                      \
    X(kUnique, kExpiredCatch, true, kNone, kNone)                                                                    \
    X(kPtr, kExpiredCatch, true, kNone, kNone)                                                                       \
    X(kMptr, kExpiredCatch, false, kNotApplicable, kNone)                                                            \
    X(kRef, kExpiredCatch, false, kNotApplicable, kNone)                                                             \
    X(kRref, kExpiredCatch, false, kNotApplicable, kNone)                                                            \
    /* --- kWrapFromValue --- */                                                                                     \
    X(kShared, kWrapFromValue, true, kNone, kNone)                                                                   \
    X(kWeak, kWrapFromValue, false, kWeakFromValue, kNone)                                                           \
    X(kUnique, kWrapFromValue, true, kNone, kNone)                                                                   \
    X(kPtr, kWrapFromValue, true, kNone, kNone)                                                                      \
    X(kMptr, kWrapFromValue, true, kNone, kNone)                                                                     \
    X(kRef, kWrapFromValue, true, kNone, kNone)                                                                      \
    X(kRref, kWrapFromValue, true, kNone, kNone)                                                                     \
    /* --- kIdentityEq (сравнение `==`/`!=` как операция над владением) --- */                                       \
    X(kShared, kIdentityEq, true, kNone, kNone)                                                                      \
    X(kWeak, kIdentityEq, false, kNotApplicable, kNone)                                                              \
    X(kUnique, kIdentityEq, false, kNotApplicable, kNone)                                                            \
    X(kPtr, kIdentityEq, false, kNotApplicable, kNone)                                                               \
    X(kMptr, kIdentityEq, false, kNotApplicable, kNone)                                                              \
    X(kRef, kIdentityEq, false, kNotApplicable, kNone)                                                               \
    X(kRref, kIdentityEq, false, kNotApplicable, kNone)                                                              \
    /* --- kPromote (unique → shared) --- */                                                                         \
    X(kShared, kPromote, false, kPromoteRequiresUnique, kNone)                                                       \
    X(kWeak, kPromote, false, kPromoteRequiresUnique, kNone)                                                         \
    X(kUnique, kPromote, true, kNone, kNone)                                                                         \
    X(kPtr, kPromote, false, kPromoteRequiresUnique, kNone)                                                          \
    X(kMptr, kPromote, false, kPromoteRequiresUnique, kNone)                                                         \
    X(kRef, kPromote, false, kPromoteRequiresUnique, kNone)                                                          \
    X(kRref, kPromote, false, kPromoteRequiresUnique, kNone)                                                         \
    /* --- kDemote (shared → unique) --- */                                                                          \
    X(kShared, kDemote, true, kNone, kNone)                                                                          \
    X(kWeak, kDemote, false, kDemoteRequiresShared, kNone)                                                           \
    X(kUnique, kDemote, false, kDemoteRequiresShared, kNone)                                                         \
    X(kPtr, kDemote, false, kDemoteRequiresShared, kNone)                                                            \
    X(kMptr, kDemote, false, kDemoteRequiresShared, kNone)                                                           \
    X(kRef, kDemote, false, kDemoteRequiresShared, kNone)                                                            \
    X(kRref, kDemote, false, kDemoteRequiresShared, kNone)                                                           \
    /* --- kSubscript (индексация СЫРОГО указателя: C-семантика элемента p[i]) --- */                                \
    X(kShared, kSubscript, false, kNotApplicable, kNone)                                                             \
    X(kWeak, kSubscript, false, kNotApplicable, kNone)                                                               \
    X(kUnique, kSubscript, false, kNotApplicable, kNone)                                                             \
    X(kPtr, kSubscript, true, kNone, kNone)                                                                          \
    X(kMptr, kSubscript, false, kNotApplicable, kNone)                                                               \
    X(kRef, kSubscript, false, kNotApplicable, kNone)                                                                \
    X(kRref, kSubscript, false, kNotApplicable, kNone)                                                               \
    /* --- kDowncast (форма эмиссии каста: результат value/ptr/shared/weak; прочие виды отклонены семантикой) --- */ \
    X(kShared, kDowncast, true, kNone, kDowncastShared)                                                              \
    X(kWeak, kDowncast, true, kNone, kDowncastWeak)                                                                  \
    X(kUnique, kDowncast, false, kNotApplicable, kNone)                                                              \
    X(kPtr, kDowncast, true, kNone, kDowncastPtr)                                                                    \
    X(kMptr, kDowncast, false, kNotApplicable, kNone)                                                                \
    X(kRef, kDowncast, false, kNotApplicable, kNone)                                                                 \
    X(kRref, kDowncast, false, kNotApplicable, kNone)                                                                \
    /* --- kMatchBind (категория match-binding по виду scrutinee) --- */                                             \
    X(kShared, kMatchBind, true, kNone, kBindShared)                                                                 \
    X(kWeak, kMatchBind, false, kMatchBindUnsupported, kNone)                                                        \
    X(kUnique, kMatchBind, false, kMatchBindUnsupported, kNone)                                                      \
    X(kPtr, kMatchBind, true, kNone, kBindPtr)                                                                       \
    X(kMptr, kMatchBind, false, kMatchBindUnsupported, kNone)                                                        \
    X(kRef, kMatchBind, true, kNone, kBindRef)                                                                       \
    X(kRref, kMatchBind, true, kNone, kBindRef)

// X-macro: строка типа-ЗНАЧЕНИЯ (вида ссылки нет). Тот же порядок операций, что в
// `TRUST_REF_OPERATION_TYPES`; полнота проверяется матричным тестом.
//   X(operation, allowed, diagnostic, lowering)
#define TRUST_REF_VALUE_OPERATION_TABLE(X)              \
    X(kDeref, false, kDerefNotReference, kNone)         \
    X(kCopyToValue, true, kNone, kNone)                 \
    X(kBindMutableRef, true, kNone, kNone)              \
    X(kWriteThrough, true, kNone, kNone)                \
    X(kReset, true, kNone, kNone)                       \
    X(kAddressOfLvalue, true, kNone, kMakeReference)    \
    X(kObserveWeak, false, kWeakRequiresShared, kNone)  \
    X(kMemberAccess, true, kNone, kNone)                \
    X(kCovariantUpcast, false, kPointeeMismatch, kNone) \
    X(kInitTracking, false, kNotApplicable, kNone)      \
    X(kExpiredCatch, false, kNotApplicable, kNone)      \
    X(kWrapFromValue, true, kNone, kNone)               \
    X(kIdentityEq, false, kNotApplicable, kNone)        \
    X(kPromote, false, kPromoteRequiresUnique, kNone)   \
    X(kDemote, false, kDemoteRequiresShared, kNone)     \
    X(kSubscript, false, kNotApplicable, kNone)         \
    X(kDowncast, true, kNone, kDowncastValue)           \
    X(kMatchBind, true, kNone, kBindRef)

struct RefOperationEntry {
    std::optional<RefType> kind; ///< nullopt — тип-значение (вида ссылки нет)
    RefOperation op;
    RefOperationRule rule;
};

inline constexpr RefOperationEntry kRefOperationTable[] = {
#define TRUST_REF_OPERATION_GEN_ENTRY(kind, op, allowed, diag, lowering) \
    {std::optional<RefType>{RefType::kind}, RefOperation::op, RefOperationRule{allowed, RefOpDiagnostic::diag, RefOpLowering::lowering}},
#define TRUST_REF_VALUE_OPERATION_GEN_ENTRY(op, allowed, diag, lowering) \
    {std::nullopt, RefOperation::op, RefOperationRule{allowed, RefOpDiagnostic::diag, RefOpLowering::lowering}},
    TRUST_REF_OPERATION_TABLE(TRUST_REF_OPERATION_GEN_ENTRY) TRUST_REF_VALUE_OPERATION_TABLE(TRUST_REF_VALUE_OPERATION_GEN_ENTRY)
#undef TRUST_REF_VALUE_OPERATION_GEN_ENTRY
#undef TRUST_REF_OPERATION_GEN_ENTRY
};

namespace detail {

/// Слотов вида: 0 — значение, 1..7 — коды `RefType` (контракт представления).
inline constexpr std::size_t kRefOperationKindSlotCount = 8;

struct RefOperationLookup {
    std::array<std::array<RefOperationRule, kRefOperationCount>, kRefOperationKindSlotCount> rules{};
    std::array<std::array<bool, kRefOperationCount>, kRefOperationKindSlotCount> present{};
};

constexpr std::size_t refOperationKindSlot(std::optional<RefType> kind) noexcept {
    return kind.has_value() ? static_cast<std::size_t>(*kind) : 0u;
}

constexpr RefOperationLookup buildRefOperationLookup() {
    RefOperationLookup lookup;
    for (const RefOperationEntry& entry : kRefOperationTable) {
        const std::size_t slot = refOperationKindSlot(entry.kind);
        const std::size_t op = static_cast<std::size_t>(entry.op);
        lookup.rules[slot][op] = entry.rule;
        lookup.present[slot][op] = true;
    }
    return lookup;
}

} // namespace detail

inline constexpr detail::RefOperationLookup kRefOperationLookup = detail::buildRefOperationLookup();

/// Семантика операции для типа-ЗНАЧЕНИЯ (вида ссылки нет): C++-правила значения — копия в
/// значение, адрес/заём (`&` → `ref`), запись, доступ к члену, оборачивание в ссылку; разыменование,
/// weak-наблюдение и прочие операции над ссылочным видом неприменимы (kNotApplicable).
/// Строка типа-значения читается той же таблицей: `refOperationRule(std::nullopt, op)`.

/// Ячейка таблицы за O(1). Отсутствие ячейки — FAULT (fail-closed; полнота проверяется тестом).
[[nodiscard]] inline RefOperationRule refOperationRule(std::optional<RefType> kind, RefOperation op) {
    const std::size_t slot = detail::refOperationKindSlot(kind);
    const std::size_t opIndex = static_cast<std::size_t>(op);
    if (slot < detail::kRefOperationKindSlotCount && opIndex < kRefOperationCount && kRefOperationLookup.present[slot][opIndex]) {
        return kRefOperationLookup.rules[slot][opIndex];
    }
    const std::string_view kindLabel = kind.has_value() ? refTypeName(*kind) : std::string_view("value");
    if (opIndex >= kRefOperationCount) {
        FAULT("ref operation table has no cell for {} × unknown operation {}", kindLabel, static_cast<int>(op));
    }
    FAULT("ref operation table has no cell for {} × operation {}", kindLabel, refOperationName(op));
}

[[nodiscard]] inline RefOperationRule refOperationRule(RefType kind, RefOperation op) {
    return refOperationRule(std::optional<RefType>{kind}, op);
}

[[nodiscard]] inline bool refOpAllowed(RefType kind, RefOperation op) {
    return refOperationRule(kind, op).allowed;
}

[[nodiscard]] inline bool refOpAllowed(std::optional<RefType> kind, RefOperation op) {
    return refOperationRule(kind, op).allowed;
}

} // namespace trust
