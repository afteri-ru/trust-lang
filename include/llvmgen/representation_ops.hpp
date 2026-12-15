#pragma once

// LLVM-столбец capability-таблицы операций представления (R63): поддерживаемое подмножество
// нативного LLVM-бэкенда (скалярный subset). Ключ — `RepresentationOperation` из нейтрального
// каталога (`analysis/representation_operations.hpp`): второго перечня операций нет (R1).
// Отсутствие записи — FAULT (fail-closed); неподдерживаемая операция — диагностика `Unsupported`.

#include "analysis/representation_operations.hpp"
#include "utils/error.hpp"

#include <cstdint>

namespace trust {

enum class LlvmRepresentationSupport : std::uint8_t {
    kSupported,
    kUnsupported,
};

// X(id, support): текущий LLVM-бэкенд — скалярный subset (литералы/return/print); ни одна операция
// представления уровня HIR не реализована, поэтому каждая запись — `kUnsupported`.
#define TRUST_LLVM_REPRESENTATION_TABLE(X)     \
    X(DerefStaticUnique, kUnsupported)         \
    X(DerefUniqueChecked, kUnsupported)        \
    X(DerefSharedLocked, kUnsupported)         \
    X(DerefWeakUpgrade, kUnsupported)          \
    X(DerefReferenceDirect, kUnsupported)      \
    X(DerefPtrChecked, kUnsupported)           \
    X(DerefOptionalUnwrap, kUnsupported)       \
    X(DerefUserOperator, kUnsupported)         \
    X(RefMakeWeak, kUnsupported)               \
    X(RefMakeDependent, kUnsupported)          \
    X(RefCopyValue, kUnsupported)              \
    X(CovariantSharedUpcast, kUnsupported)     \
    X(CovariantPtrUpcast, kUnsupported)        \
    X(LogicalConversionNumeric, kUnsupported)  \
    X(LogicalConversionString, kUnsupported)   \
    X(LogicalConversionOptional, kUnsupported) \
    X(LogicalConversionAny, kUnsupported)      \
    X(LogicalConversionUser, kUnsupported)     \
    X(CheckedArithmeticOverflow, kUnsupported) \
    X(CheckedDivZero, kUnsupported)            \
    X(StringConcat, kUnsupported)              \
    X(StringRepeat, kUnsupported)              \
    X(TensorFromString, kUnsupported)          \
    X(TensorFromDict, kUnsupported)            \
    X(TensorFromRange, kUnsupported)           \
    X(CollectionLiteral, kUnsupported)         \
    X(QualifiedMemberAccess, kUnsupported)     \
    X(BaseInitialization, kUnsupported)        \
    X(NativeCallBoundary, kUnsupported)        \
    X(DynamicTypeCheck, kUnsupported)          \
    X(DynamicCast, kUnsupported)               \
    X(AnyCast, kUnsupported)                   \
    X(ResetHandle, kUnsupported)               \
    X(ResetOptional, kUnsupported)

[[nodiscard]] inline LlvmRepresentationSupport llvmRepresentationSupport(RepresentationOperation op) {
    switch (op) {
#define TRUST_LLVM_REPRESENTATION_CASE(id, support) \
    case RepresentationOperation::id:               \
        return LlvmRepresentationSupport::support;
        TRUST_LLVM_REPRESENTATION_TABLE(TRUST_LLVM_REPRESENTATION_CASE)
#undef TRUST_LLVM_REPRESENTATION_CASE
    case RepresentationOperation::kCount:
        break;
    }
    FAULT("LLVM capability table has no record for RepresentationOperation {}", static_cast<int>(op));
}

[[nodiscard]] inline bool llvmRepresentationSupported(RepresentationOperation op) {
    return llvmRepresentationSupport(op) == LlvmRepresentationSupport::kSupported;
}

} // namespace trust
