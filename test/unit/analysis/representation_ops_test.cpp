// test/unit/analysis/representation_ops_test.cpp
// R63: нейтральный каталог операций представления — полнота, владелец, матрица
// «операция × бэкенд» (C++/LLVM/SMT, per-operation fail-closed) и отображение фактов AST.

#include "analysis/representation_operations.hpp"
#include "analysis/representation_operation_facts.hpp"
#include "llvmgen/representation_ops.hpp"
#include "solver/representation_ops.hpp"
#include "target/representation_ops.hpp"

#include "gtest/gtest.h"

#include <array>
#include <cstdint>
#include <utility>

namespace trust {
namespace {

TEST(RepresentationOperationsTest, CatalogComplete) {
    ASSERT_GT(static_cast<int>(RepresentationOperation::kCount), 0);
    for (int i = 0; i < static_cast<int>(RepresentationOperation::kCount); ++i) {
        const auto op = static_cast<RepresentationOperation>(i);
        const RepresentationOperationInfo info = representationOperationInfo(op);
        EXPECT_FALSE(info.name.empty()) << "op #" << i;
        EXPECT_EQ(representationOperationName(op), info.name);
    }
}

TEST(RepresentationOperationsTest, CatalogOwners) {
    EXPECT_EQ(representationOperationInfo(RepresentationOperation::DerefSharedLocked).owner, RepresentationOwner::kRefTyper);
    EXPECT_EQ(representationOperationInfo(RepresentationOperation::CheckedArithmeticOverflow).owner, RepresentationOwner::kBinaryTyper);
    EXPECT_EQ(representationOperationInfo(RepresentationOperation::NativeCallBoundary).owner, RepresentationOwner::kCallTyper);
    EXPECT_EQ(representationOperationInfo(RepresentationOperation::QualifiedMemberAccess).owner, RepresentationOwner::kAccessResolver);
    EXPECT_EQ(representationOperationInfo(RepresentationOperation::CollectionLiteral).owner, RepresentationOwner::kContainerTyper);
}

TEST(RepresentationOperationsTest, MatrixOperationByBackend) {
    for (int i = 0; i < static_cast<int>(RepresentationOperation::kCount); ++i) {
        const auto op = static_cast<RepresentationOperation>(i);
        EXPECT_TRUE(cppRepresentationSupported(op)) << representationOperationName(op);
        // Текущий LLVM-бэкенд — скалярный subset: ни одна операция представления не реализована.
        EXPECT_FALSE(llvmRepresentationSupported(op)) << representationOperationName(op);
        // SMT-кодирование чистых выражений MIR: операции представления HIR — вне envelope.
        EXPECT_EQ(smtRepresentationSupport(op), SmtRepresentationSupport::kEnvelope) << representationOperationName(op);
    }
}

TEST(RepresentationOperationsTest, FactMapping) {
    using TL = RefTakeExpr::TakeLowering;
    const std::array<std::pair<TL, RepresentationOperation>, 8> takeMapping = {{
        {TL::Direct, RepresentationOperation::DerefPtrChecked},
        {TL::StaticUnique, RepresentationOperation::DerefStaticUnique},
        {TL::UniqueDirect, RepresentationOperation::DerefUniqueChecked},
        {TL::SharedLocked, RepresentationOperation::DerefSharedLocked},
        {TL::WeakUpgrade, RepresentationOperation::DerefWeakUpgrade},
        {TL::UserOperator, RepresentationOperation::DerefUserOperator},
        {TL::ReferenceDirect, RepresentationOperation::DerefReferenceDirect},
        {TL::OptionalUnwrap, RepresentationOperation::DerefOptionalUnwrap},
    }};
    for (const auto& [lowering, operation] : takeMapping) {
        EXPECT_EQ(representationOperationOf(lowering), operation);
        EXPECT_TRUE(cppRepresentationSupported(operation));
        EXPECT_FALSE(llvmRepresentationSupported(operation));
        EXPECT_EQ(smtRepresentationSupport(operation), SmtRepresentationSupport::kEnvelope);
    }

    EXPECT_FALSE(representationOperationOf(LogicalConversion::None).has_value());
    EXPECT_EQ(representationOperationOf(LogicalConversion::Identity), RepresentationOperation::LogicalConversionNumeric);
    EXPECT_EQ(representationOperationOf(LogicalConversion::NotZero), RepresentationOperation::LogicalConversionNumeric);
    EXPECT_EQ(representationOperationOf(LogicalConversion::NonEmpty), RepresentationOperation::LogicalConversionString);
    EXPECT_EQ(representationOperationOf(LogicalConversion::HasValue), RepresentationOperation::LogicalConversionOptional);
    EXPECT_EQ(representationOperationOf(LogicalConversion::RuntimeAny), RepresentationOperation::LogicalConversionAny);
    EXPECT_EQ(representationOperationOf(LogicalConversion::UserConversion), RepresentationOperation::LogicalConversionUser);

    EXPECT_FALSE(representationOperationOf(RuntimeCheckKind::kNone).has_value());
    EXPECT_EQ(representationOperationOf(RuntimeCheckKind::kIntOverflow), RepresentationOperation::CheckedArithmeticOverflow);
    EXPECT_EQ(representationOperationOf(RuntimeCheckKind::kDivZero), RepresentationOperation::CheckedDivZero);
    EXPECT_EQ(representationOperationOf(RuntimeCheckKind::kDerefNull), RepresentationOperation::DerefPtrChecked);

    RefMakeExpr make(ParserToken::Kind::RefMakeExpr);
    make.m_lowering = RefMakeExpr::MakeLowering::kWeak;
    EXPECT_EQ(representationOperationOf(make), RepresentationOperation::RefMakeWeak);
    make.m_lowering = RefMakeExpr::MakeLowering::kDependent;
    EXPECT_EQ(representationOperationOf(make), RepresentationOperation::RefMakeDependent);
    make.m_lowering = RefMakeExpr::MakeLowering::kFunctionPointer;
    EXPECT_FALSE(representationOperationOf(make).has_value());
    make.m_lowering = RefMakeExpr::MakeLowering::kUnset;
    EXPECT_FALSE(representationOperationOf(make).has_value());
}

} // namespace
} // namespace trust
