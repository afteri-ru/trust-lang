#pragma once

// SMT-столбец capability-таблицы операций представления (R63): моделируемость операции в
// VC-кодировании / попадание в verification envelope. Ключ — `RepresentationOperation` из
// нейтрального каталога (`analysis/representation_operations.hpp`): второго перечня нет (R1).
// Отсутствие записи — FAULT (fail-closed).

#include "analysis/representation_operations.hpp"
#include "utils/error.hpp"

#include <cstdint>

namespace trust {

enum class SmtRepresentationSupport : std::uint8_t {
    kModeled,  ///< операция моделируется VC-кодированием
    kEnvelope, ///< вне verification envelope (VC пропускается с диагностикой)
};

// X(id, support): VC-кодирование работает с чистыми выражениями MIR (скаляры/арифметика/контракты);
// операции представления HIR (ссылки, рантайм-хелперы, коллекции) в envelope не моделируются.
#define TRUST_SMT_REPRESENTATION_TABLE(X)   \
    X(DerefStaticUnique, kEnvelope)         \
    X(DerefUniqueChecked, kEnvelope)        \
    X(DerefSharedLocked, kEnvelope)         \
    X(DerefWeakUpgrade, kEnvelope)          \
    X(DerefReferenceDirect, kEnvelope)      \
    X(DerefPtrChecked, kEnvelope)           \
    X(DerefOptionalUnwrap, kEnvelope)       \
    X(DerefUserOperator, kEnvelope)         \
    X(RefMakeWeak, kEnvelope)               \
    X(RefMakeDependent, kEnvelope)          \
    X(RefCopyValue, kEnvelope)              \
    X(CovariantSharedUpcast, kEnvelope)     \
    X(CovariantPtrUpcast, kEnvelope)        \
    X(LogicalConversionNumeric, kEnvelope)  \
    X(LogicalConversionString, kEnvelope)   \
    X(LogicalConversionOptional, kEnvelope) \
    X(LogicalConversionAny, kEnvelope)      \
    X(LogicalConversionUser, kEnvelope)     \
    X(CheckedArithmeticOverflow, kEnvelope) \
    X(CheckedDivZero, kEnvelope)            \
    X(StringConcat, kEnvelope)              \
    X(StringRepeat, kEnvelope)              \
    X(TensorFromString, kEnvelope)          \
    X(TensorFromDict, kEnvelope)            \
    X(TensorFromRange, kEnvelope)           \
    X(CollectionLiteral, kEnvelope)         \
    X(QualifiedMemberAccess, kEnvelope)     \
    X(BaseInitialization, kEnvelope)        \
    X(NativeCallBoundary, kEnvelope)        \
    X(DynamicTypeCheck, kEnvelope)          \
    X(DynamicCast, kEnvelope)               \
    X(AnyCast, kEnvelope)                   \
    X(ResetHandle, kEnvelope)               \
    X(ResetOptional, kEnvelope)

[[nodiscard]] inline SmtRepresentationSupport smtRepresentationSupport(RepresentationOperation op) {
    switch (op) {
#define TRUST_SMT_REPRESENTATION_CASE(id, support) \
    case RepresentationOperation::id:              \
        return SmtRepresentationSupport::support;
        TRUST_SMT_REPRESENTATION_TABLE(TRUST_SMT_REPRESENTATION_CASE)
#undef TRUST_SMT_REPRESENTATION_CASE
    case RepresentationOperation::kCount:
        break;
    }
    FAULT("SMT capability table has no record for RepresentationOperation {}", static_cast<int>(op));
}

} // namespace trust
