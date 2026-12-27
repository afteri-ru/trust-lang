// test/unit/types/function_type_match_test.cpp
// Совместимость значений функционального типа (types/call/function_type_match.hpp):
// void-нормализация INVALID↔`:Void`, параметры/возврат/variadic, не-функция.

#include "support/cpp_facts_test_util.hpp"
#include "types/call/function_type_match.hpp"
#include "types/call/overload_resolve.hpp"
#include "types/names.hpp"
#include "types/type_system.hpp"
#include "types/typekind.hpp"
#include "types/type_id.hpp"
#include "session/context.hpp"
#include "gtest/gtest.h"

#include <memory>
#include <vector>

namespace trust {
namespace {

class FunctionTypeMatchTest : public ::testing::Test {
  protected:
    Context m_ctx;
    std::unique_ptr<TypeSystem> m_types;
    TargetContract m_target;
    void SetUp() override {
        m_types = std::make_unique<TypeSystem>(m_ctx.diag(), m_ctx.opts());
        m_ctx.setTypes(m_types.get());
        test::installTargetFacts(m_ctx, m_target);
    }
    [[nodiscard]] TypeId id(std::string_view name) const { return m_types->read().getType(name); }
};

TEST_F(FunctionTypeMatchTest, VoidSpellingsAreCompatible) {
    const TypeId i32 = id(type::Int32);
    const TypeId noReturn = m_types->interner().getOrCreateFunctionType(INVALID_TYPE_ID, {i32});
    const TypeId explicitVoid = m_types->interner().getOrCreateFunctionType(id(type::Void), {i32});
    EXPECT_NE(noReturn, explicitVoid); // разные TypeKind-биты — но семантически совместимы
    EXPECT_TRUE(functionValueTypesCompatible(m_types->read(), noReturn, explicitVoid));
}

TEST_F(FunctionTypeMatchTest, ReturnAndParameterMismatch) {
    const TypeId i32 = id(type::Int32);
    const TypeId f64 = id(type::Float64);
    const TypeId retI32 = m_types->interner().getOrCreateFunctionType(i32, {i32});
    const TypeId retF64 = m_types->interner().getOrCreateFunctionType(f64, {i32});
    const TypeId paramF64 = m_types->interner().getOrCreateFunctionType(i32, {f64});
    EXPECT_FALSE(functionValueTypesCompatible(m_types->read(), retI32, retF64));
    EXPECT_FALSE(functionValueTypesCompatible(m_types->read(), retI32, paramF64));
}

TEST_F(FunctionTypeMatchTest, VariadicAndNonFunction) {
    const TypeId i32 = id(type::Int32);
    const TypeId any = id(type_generic::Any);
    const TypeId autoId = id(type_generic::Auto);
    const TypeId fixed = m_types->interner().getOrCreateFunctionType(i32, {i32});
    const TypeId variadicAuto = m_types->interner().getOrCreateFunctionType(i32, {i32}, autoId);
    const TypeId variadicAny = m_types->interner().getOrCreateFunctionType(i32, {i32}, any);
    EXPECT_FALSE(functionValueTypesCompatible(m_types->read(), fixed, variadicAuto));
    EXPECT_FALSE(functionValueTypesCompatible(m_types->read(), variadicAuto, variadicAny));
    EXPECT_FALSE(functionValueTypesCompatible(m_types->read(), fixed, i32));
}

TEST_F(FunctionTypeMatchTest, SignatureShapesCompareVariadicPackAndVoidNormalization) {
    const TypeId i32 = id(type::Int32);
    const TypeId any = id(type_generic::Any);
    const TypeId noReturn = m_types->interner().getOrCreateFunctionType(INVALID_TYPE_ID, {i32});
    const TypeId explicitVoid = m_types->interner().getOrCreateFunctionType(id(type::Void), {i32});
    const TypeId variadic = m_types->interner().getOrCreateFunctionType(i32, {i32}, any);
    // Форма сигнатур: возврат/параметры/variadic/pack — разные формы не совпадают.
    EXPECT_TRUE(signatureShapesEqual(m_types->read(), noReturn, noReturn));
    EXPECT_TRUE(signatureShapesEqual(m_types->read(), noReturn, explicitVoid)); // нормализация void
    EXPECT_FALSE(signatureShapesEqual(m_types->read(), noReturn, variadic));    // variadic-слот — другая форма
    EXPECT_FALSE(signatureShapesEqual(m_types->read(), noReturn, i32));         // не функция
}

TEST_F(FunctionTypeMatchTest, FunctionAddressConvertsToFunctionalValue) {
    const TypeId i32 = id(type::Int32);
    const TypeId fn = m_types->interner().getOrCreateFunctionType(i32, {i32});
    const TypeId ptr = m_types->interner().getOrCreateRefType(RefType::kPtr, fn);
    EXPECT_NE(ptr, fn);
    EXPECT_EQ(overloadConversionRank(m_types->read(), ptr, fn), conversion_rank::rank(conversion_rank::Tier::kExact));
    EXPECT_EQ(overloadConversionRank(m_types->read(), fn, ptr), conversion_rank::kNotViable);
}

TEST_F(FunctionTypeMatchTest, TrustedFunctionAddressConvertsToWeakFunctionalValue) {
    const TypeId i32 = id(type::Int32);
    const TypeId fnWeak = m_types->interner().getOrCreateFunctionType(i32, {i32});
    const TypeId fnTrusted = m_types->interner().getOrCreateFunctionType(i32, {i32}, INVALID_TYPE_ID, /*hasTrust=*/true);
    const TypeId ptrTrusted = m_types->interner().getOrCreateRefType(RefType::kPtr, fnTrusted);
    EXPECT_NE(fnWeak, fnTrusted);
    EXPECT_TRUE(functionValueTypesCompatible(m_types->read(), fnTrusted, fnWeak));
    EXPECT_EQ(overloadConversionRank(m_types->read(), ptrTrusted, fnWeak), conversion_rank::rank(conversion_rank::Tier::kExact));
    EXPECT_FALSE(functionValueTypesCompatible(m_types->read(), fnWeak, fnTrusted));
}

TEST_F(FunctionTypeMatchTest, FunctionAddressUnifiesWithFunctionalParameter) {
    const TypeId i32 = id(type::Int32);
    const TypeId fn = m_types->interner().getOrCreateFunctionType(i32, {i32});
    const TypeId ptr = m_types->interner().getOrCreateRefType(RefType::kPtr, fn);
    const TypeId callee = m_types->interner().getOrCreateFunctionType(i32, {fn, i32});
    TemplateDeduction ded;
    const std::vector<TypeId> args{ptr, i32};
    EXPECT_TRUE(unifyTemplateSignature(m_types->read(), callee, args, ded));
}

} // namespace
} // namespace trust