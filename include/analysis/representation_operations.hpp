#pragma once

// Нейтральный (бэкенд-независимый) каталог операций представления/понижения (R63).
// ЕДИНСТВЕННЫЙ перечень операций: каждая lowering/representation-операция, которую семантика/понижение
// порождает для бэкендов, имеет ровно одну запись здесь: контракт (имя) и семантический владелец
// проверки. Требуемые семантические факты каталог не дублирует — их читают через аксессоры
// владельцев (`runtimeCheckOf`, `LogicalConversion`, `RefTakeExpr::TakeLowering` и т.п., R1).
// Реализация операции для конкретного бэкенда — столбец его capability-таблицы
// (`target` для C++, `llvmgen`, `solver`), ключуемый `RepresentationOperation`.
// Отсутствие записи в столбце бэкенда — FAULT (fail-closed, не тихий пропуск).

#include "utils/error.hpp"

#include <cstdint>
#include <string_view>

namespace trust {

/// Семантический владелец проверки допустимости операции (R62: проверка — ОДИН раз до HIR).
enum class RepresentationOwner : std::uint8_t {
    kRefTyper,
    kTyperBase,
    kBinaryTyper,
    kContainerTyper,
    kCallTyper,
    kAccessResolver,
    kDeclAnalyzer,
    kVerifyRepresentation,
};

/// Операции представления/понижения (R63). Формат записи X:
///   X(id, "имя", owner)
#define TRUST_REPRESENTATION_OPERATION_TABLE(X)                               \
    X(DerefStaticUnique, "deref-static-unique", kRefTyper)                    \
    X(DerefUniqueChecked, "deref-unique-checked", kRefTyper)                  \
    X(DerefSharedLocked, "deref-shared-locked", kRefTyper)                    \
    X(DerefWeakUpgrade, "deref-weak-upgrade", kRefTyper)                      \
    X(DerefReferenceDirect, "deref-reference-direct", kRefTyper)              \
    X(DerefPtrChecked, "deref-ptr-checked", kRefTyper)                        \
    X(DerefOptionalUnwrap, "deref-optional-unwrap", kRefTyper)                \
    X(DerefUserOperator, "deref-user-operator", kRefTyper)                    \
    X(RefMakeWeak, "ref-make-weak", kRefTyper)                                \
    X(RefMakeDependent, "ref-make-dependent", kRefTyper)                      \
    X(RefCopyValue, "ref-copy-value", kTyperBase)                             \
    X(CovariantSharedUpcast, "covariant-shared-upcast", kTyperBase)           \
    X(CovariantPtrUpcast, "covariant-ptr-upcast", kTyperBase)                 \
    X(LogicalConversionNumeric, "logical-conversion-numeric", kBinaryTyper)   \
    X(LogicalConversionString, "logical-conversion-string", kBinaryTyper)     \
    X(LogicalConversionOptional, "logical-conversion-optional", kBinaryTyper) \
    X(LogicalConversionAny, "logical-conversion-any", kBinaryTyper)           \
    X(LogicalConversionUser, "logical-conversion-user", kBinaryTyper)         \
    X(CheckedArithmeticOverflow, "checked-arithmetic-overflow", kBinaryTyper) \
    X(CheckedDivZero, "checked-div-zero", kBinaryTyper)                       \
    X(StringConcat, "string-concat", kBinaryTyper)                            \
    X(StringRepeat, "string-repeat", kBinaryTyper)                            \
    X(TensorFromString, "tensor-from-string", kContainerTyper)                \
    X(TensorFromDict, "tensor-from-dict", kContainerTyper)                    \
    X(TensorFromRange, "tensor-from-range", kContainerTyper)                  \
    X(CollectionLiteral, "collection-literal", kContainerTyper)               \
    X(QualifiedMemberAccess, "qualified-member-access", kAccessResolver)      \
    X(BaseInitialization, "base-initialization", kCallTyper)                  \
    X(NativeCallBoundary, "native-call-boundary", kCallTyper)                 \
    X(DynamicTypeCheck, "dynamic-type-check", kBinaryTyper)                   \
    X(DynamicCast, "dynamic-cast", kBinaryTyper)                              \
    X(AnyCast, "any-cast", kBinaryTyper)                                      \
    X(ResetHandle, "reset-handle", kTyperBase)                                \
    X(ResetOptional, "reset-optional", kTyperBase)

/// Идентификатор операции представления.
enum class RepresentationOperation : std::uint8_t {
#define TRUST_REPRESENTATION_OPERATION_ENUM(id, name, owner) id,
    TRUST_REPRESENTATION_OPERATION_TABLE(TRUST_REPRESENTATION_OPERATION_ENUM)
#undef TRUST_REPRESENTATION_OPERATION_ENUM
        kCount,
};

/// Запись каталога: контракт операции (имя) и семантический владелец проверки.
struct RepresentationOperationInfo {
    std::string_view name;
    RepresentationOwner owner;
};

/// Свойства операции из единственной таблицы (switch покрывает все значения; неизвестное — FAULT).
[[nodiscard]] inline RepresentationOperationInfo representationOperationInfo(RepresentationOperation op) {
    switch (op) {
#define TRUST_REPRESENTATION_OPERATION_INFO(id, name, owner) \
    case RepresentationOperation::id:                        \
        return {name, RepresentationOwner::owner};
        TRUST_REPRESENTATION_OPERATION_TABLE(TRUST_REPRESENTATION_OPERATION_INFO)
#undef TRUST_REPRESENTATION_OPERATION_INFO
    case RepresentationOperation::kCount:
        break;
    }
    FAULT("unknown RepresentationOperation value {}", static_cast<int>(op));
}

[[nodiscard]] inline std::string_view representationOperationName(RepresentationOperation op) {
    return representationOperationInfo(op).name;
}

} // namespace trust
