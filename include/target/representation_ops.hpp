#pragma once

// C++-столбец capability-таблицы операций представления (R63): поддержка операции C++-бэкендом.
// Ключ — `RepresentationOperation` из нейтрального каталога (`analysis/representation_operations.hpp`):
// второго перечня операций нет (R1). Недостающая запись — FAULT (fail-closed, не тихий пропуск).
// Целевые факты (требуемый стандарт/рантайм-символ) принадлежат их владельцам (`target/cpp_features.hpp`,
// `target/runtime_symbols.hpp`, `semantic/verify/representation_checks`); столбец их не дублирует.

#include "analysis/representation_operations.hpp"
#include "utils/error.hpp"

#include <cstdint>

namespace trust {

// X(id, supported): C++ — основной (полный) бэкенд, каждая операция представления поддержана.
#define TRUST_CPP_REPRESENTATION_TABLE(X) \
    X(DerefStaticUnique, true)            \
    X(DerefUniqueChecked, true)           \
    X(DerefSharedLocked, true)            \
    X(DerefWeakUpgrade, true)             \
    X(DerefReferenceDirect, true)         \
    X(DerefPtrChecked, true)              \
    X(DerefOptionalUnwrap, true)          \
    X(DerefUserOperator, true)            \
    X(RefMakeWeak, true)                  \
    X(RefMakeDependent, true)             \
    X(RefCopyValue, true)                 \
    X(CovariantSharedUpcast, true)        \
    X(CovariantPtrUpcast, true)           \
    X(LogicalConversionNumeric, true)     \
    X(LogicalConversionString, true)      \
    X(LogicalConversionOptional, true)    \
    X(LogicalConversionAny, true)         \
    X(LogicalConversionUser, true)        \
    X(CheckedArithmeticOverflow, true)    \
    X(CheckedDivZero, true)               \
    X(StringConcat, true)                 \
    X(StringRepeat, true)                 \
    X(TensorFromString, true)             \
    X(TensorFromDict, true)               \
    X(TensorFromRange, true)              \
    X(CollectionLiteral, true)            \
    X(QualifiedMemberAccess, true)        \
    X(BaseInitialization, true)           \
    X(NativeCallBoundary, true)           \
    X(DynamicTypeCheck, true)             \
    X(DynamicCast, true)                  \
    X(AnyCast, true)                      \
    X(ResetHandle, true)                  \
    X(ResetOptional, true)

[[nodiscard]] inline bool cppRepresentationSupported(RepresentationOperation op) {
    switch (op) {
#define TRUST_CPP_REPRESENTATION_CASE(id, supported) \
    case RepresentationOperation::id:                \
        return supported;
        TRUST_CPP_REPRESENTATION_TABLE(TRUST_CPP_REPRESENTATION_CASE)
#undef TRUST_CPP_REPRESENTATION_CASE
    case RepresentationOperation::kCount:
        break;
    }
    FAULT("C++ capability table has no record for RepresentationOperation {}", static_cast<int>(op));
}

} // namespace trust
