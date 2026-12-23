// test/unit/types/builtin_callables_test.cpp
// [call.single-entity-and-axes]: встроенные вызываемые операции имеют детерминированную идентичность (`DeclId`) и запись
// `BuiltinOp` в едином реестре `Callable` (ключ — `DeclId`); вид операции читается из записи.
#include "analysis/builtin_catalog.hpp"
#include "location/decl_id.hpp"
#include "target/runtime_symbols.hpp"
#include "types/intrinsics.hpp"
#include "types/names.hpp"
#include "types/registry/builtin_callables.hpp"
#include "types/type_system.hpp"
#include "session/context.hpp"

#include <gtest/gtest.h>
#include <memory>
#include <type_traits>
#include <variant>

namespace trust {

// [call.single-entity-and-axes]: запись реестра `Callable` — строгий sum-type (ровно один вариант, no "neither/both" optional).
static_assert(std::is_same_v<CallableRegistry::Record, std::variant<CallableOverload, BuiltinOp>>,
              "CallableRegistry::Record must be a strict sum-type of declared overload or builtin op ([call.single-entity-and-axes])");
static_assert(std::variant_size_v<CallableRegistry::Record> == 2,
              "CallableRegistry::Record must have exactly two alternatives ([call.single-entity-and-axes])");
static_assert(!std::is_default_constructible_v<BuiltinOp>, "BuiltinOp requires an explicit operation: no default payload ([call.single-entity-and-axes])");

TEST(BuiltinCallablesTest, IntrinsicRecordIsRegisteredAndInvertible) {
    Context ctx;
    TypeSystem types(ctx.diag(), ctx.opts());
    const DeclId expected = intrinsicDeclId(IntrinsicId::kIif);
    EXPECT_TRUE(expected.isValid());
    EXPECT_EQ(intrinsicDeclId(IntrinsicId::kIif), expected);
    EXPECT_NE(intrinsicDeclId(IntrinsicId::kIif), intrinsicDeclId(IntrinsicId::kSizeof));
    const BuiltinOp* op = types.callables().builtinOpOf(expected);
    ASSERT_NE(op, nullptr);
    EXPECT_EQ(op->kind(), BuiltinOpKind::kIntrinsic);
    ASSERT_TRUE(op->intrinsic().has_value());
    EXPECT_EQ(*op->intrinsic(), IntrinsicId::kIif);
    EXPECT_EQ(types.callables().builtinOpOf(DeclId{}), nullptr);
}

TEST(BuiltinCallablesTest, RuntimeSymbolRecordIsRegistered) {
    Context ctx;
    TypeSystem types(ctx.diag(), ctx.opts());
    const DeclId id = runtimeSymbolDeclId(RuntimeSymbolId::kTrustPrint);
    EXPECT_TRUE(id.isValid());
    EXPECT_NE(id, runtimeSymbolDeclId(RuntimeSymbolId::kTrustPrintErr));
    const BuiltinOp* op = types.callables().builtinOpOf(id);
    ASSERT_NE(op, nullptr);
    EXPECT_EQ(op->kind(), BuiltinOpKind::kRuntimeSymbol);
    EXPECT_EQ(op->runtime(), RuntimeSymbolId::kTrustPrint);
}

TEST(BuiltinCallablesTest, FormatTargetsAreOrdinaryFunctionDeclarations) {
    Context ctx;
    TypeSystem types(ctx.diag(), ctx.opts());
    for (const RuntimeSymbolId id : {RuntimeSymbolId::kFormatPrintf, RuntimeSymbolId::kFormatDynamic}) {
        const DeclId decl = runtimeSymbolDeclId(id);
        EXPECT_TRUE(decl.isValid());
        const BuiltinOp* op = types.callables().builtinOpOf(decl);
        ASSERT_NE(op, nullptr);
        EXPECT_EQ(op->kind(), BuiltinOpKind::kRuntimeSymbol);
        EXPECT_EQ(op->runtime(), id);
    }
    EXPECT_EQ(types.callables().argumentLoweringOf(runtimeSymbolDeclId(RuntimeSymbolId::kFormatPrintf)), ArgumentLowering::kPassthrough);
    EXPECT_EQ(types.callables().argumentLoweringOf(runtimeSymbolDeclId(RuntimeSymbolId::kFormatDynamic)), ArgumentLowering::kPrintFormatArgs);
    const DeclId stdFormat = builtinStdFormatDeclId();
    EXPECT_TRUE(stdFormat.isValid());
    EXPECT_EQ(types.callables().builtinOpOf(stdFormat), nullptr);
    EXPECT_TRUE(types.callables().containsOverload(stdFormat));
    EXPECT_TRUE(types.callables().get(stdFormat).signatureDependent);
    EXPECT_EQ(types.callables().argumentLoweringOf(stdFormat), ArgumentLowering::kPrintFormatArgs);
}

TEST(BuiltinCallablesTest, TensorMethodsAreSyntheticMethodDeclarations) {
    Context ctx;
    TypeSystem types(ctx.diag(), ctx.opts());
    const DeclId sumId = builtinTensorMethodDeclId("sum");
    EXPECT_TRUE(sumId.isValid());
    EXPECT_TRUE(types.callables().containsOverload(sumId));
    EXPECT_EQ(types.callables().builtinOpOf(sumId), nullptr);
    const CallableOverload& method = types.callables().get(sumId);
    EXPECT_TRUE(method.signatureDependent);
    EXPECT_EQ(method.argumentLowering, ArgumentLowering::kDeclared);
    EXPECT_NE(method.signature, INVALID_TYPE_ID);
    EXPECT_NE(types.read().store().getTypeDataAs<FunctionTypeData>(method.signature), nullptr);
    EXPECT_FALSE(builtinTensorMethodDeclId("not_a_tensor_method").isValid());
}

static_assert(std::is_same_v<CallableRegistry::Record, std::variant<CallableOverload, BuiltinOp>>, "CallableRegistry::Record must be a strict tagged sum-type");

TEST(BuiltinCallablesTest, RecordIsTaggedSumType) {
    Context ctx;
    TypeSystem types(ctx.diag(), ctx.opts());
    const auto* intrinsicRecord = types.callables().recordOf(intrinsicDeclId(IntrinsicId::kIif));
    ASSERT_NE(intrinsicRecord, nullptr);
    EXPECT_TRUE(std::holds_alternative<BuiltinOp>(*intrinsicRecord));
    const auto* overloadRecord = types.callables().recordOf(builtinStdFormatDeclId());
    ASSERT_NE(overloadRecord, nullptr);
    EXPECT_TRUE(std::holds_alternative<CallableOverload>(*overloadRecord));
    EXPECT_EQ(types.callables().recordOf(DeclId{}), nullptr);
}

TEST(BuiltinCallablesTest, DescriptorIsSingleSourceForIdentitySignatureLoweringAndChecker) {
    // [call.single-entity-and-axes]/[fact.single-derivation]: дескриптор — единственное описание встроенной операции; поиск по имени и по
    // `DeclId` даёт одну и ту же запись (категория/сигнатура/понижение/проверочный хук).
    const auto printByName = builtinCallableByName("_print_");
    ASSERT_TRUE(printByName.has_value());
    EXPECT_EQ(printByName->decl, runtimeSymbolDeclId(RuntimeSymbolId::kTrustPrint));
    EXPECT_EQ(printByName->kind(), BuiltinOpKind::kRuntimeSymbol);
    EXPECT_EQ(printByName->signature(), BuiltinSignatureKind::kPrintVariadic);
    EXPECT_EQ(printByName->checker(), BuiltinCheckerKind::kPrintFormat);
    EXPECT_EQ(printByName->lowering(), ArgumentLowering::kPrintFormatArgs);
    const auto printByDecl = builtinCallableOfDecl(printByName->decl);
    ASSERT_TRUE(printByDecl.has_value());
    EXPECT_EQ(printByDecl->sourceName(), "_print_");
    EXPECT_EQ(printByDecl->runtime(), RuntimeSymbolId::kTrustPrint);
    EXPECT_FALSE(printByDecl->intrinsic().has_value());

    const auto assertByName = builtinCallableByName("trust::intrinsic_assert");
    ASSERT_TRUE(assertByName.has_value());
    EXPECT_EQ(assertByName->kind(), BuiltinOpKind::kIntrinsic);
    EXPECT_EQ(assertByName->intrinsic(), IntrinsicId::kTrustAssert);
    EXPECT_EQ(assertByName->checker(), BuiltinCheckerKind::kIntrinsicAssert);
    EXPECT_EQ(assertByName->signature(), BuiltinSignatureKind::kNone);

    const auto printfDesc = builtinCallableOfDecl(runtimeSymbolDeclId(RuntimeSymbolId::kFormatPrintf));
    ASSERT_TRUE(printfDesc.has_value());
    EXPECT_EQ(printfDesc->signature(), BuiltinSignatureKind::kFormatPrintf);
    EXPECT_EQ(printfDesc->lowering(), ArgumentLowering::kPassthrough);
    const auto dynamicDesc = builtinCallableOfDecl(runtimeSymbolDeclId(RuntimeSymbolId::kFormatDynamic));
    ASSERT_TRUE(dynamicDesc.has_value());
    EXPECT_EQ(dynamicDesc->signature(), BuiltinSignatureKind::kFormatDynamic);

    EXPECT_FALSE(builtinCallableByName("not_a_builtin_callable").has_value());
    EXPECT_FALSE(builtinCallableOfDecl(DeclId{}).has_value());
}

TEST(BuiltinCallablesTest, CallOperatorAndVariantIdentityUseStructuralCode) {
    Context ctx;
    TypeSystem types(ctx.diag(), ctx.opts());
    ctx.setTypes(&types);
    const TypeId i32 = types.read().getType(type::Int32);
    const TypeId f1 = types.interner().getOrCreateFunctionType(i32, {i32});
    const TypeId f2 = types.interner().getOrCreateFunctionType(i32, {});
    const DeclId op1 = builtinCallOperatorDeclId(types.identity(), f1);
    EXPECT_TRUE(op1.isValid());
    EXPECT_EQ(op1, builtinCallOperatorDeclId(types.identity(), f1));
    EXPECT_NE(op1, builtinCallOperatorDeclId(types.identity(), f2));

    const DeclId altA = builtinVariantAlternativeDeclId(types.identity(), i32, "A");
    EXPECT_TRUE(altA.isValid());
    EXPECT_NE(altA, builtinVariantAlternativeDeclId(types.identity(), i32, "B"));
}

} // namespace trust
