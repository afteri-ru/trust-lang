// test/unit/semantic/verify_typed_ast_test.cpp
// Гейт типизированной AST: проверка материализации фактов, которые кодоген читает без
// пере-резолва. Нарушение — ICE-политика (здесь проверяется возвращаемое описание).
#include "semantic/verify/verify_typed_ast.hpp"
#include "ast/ast_nodes.hpp"
#include "ast/binary_op.hpp"
#include "location/decl_id.hpp"
#include "session/context.hpp"
#include "types/type_system.hpp"
#include "types/names.hpp"

#include <gtest/gtest.h>

#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace trust {

namespace {

class VerifyTypedAstTest : public ::testing::Test {
  protected:
    void SetUp() override {
        m_types = std::make_unique<TypeSystem>(m_ctx.diag(), m_ctx.opts());
        m_ctx.setTypes(m_types.get());
    }

    [[nodiscard]] std::optional<std::string> verify(const std::vector<AstNodePtr>& roots) const { return verifyTypedAst(*m_types, roots); }

    [[nodiscard]] QualType q(TypeId id) const { return QualType::fromTypeId(id); }

    Context m_ctx;
    std::unique_ptr<TypeSystem> m_types;
};

AstNodePtr intLit() {
    return std::make_shared<Literal>(ParserToken::Kind::IntLiteral, "1");
}

} // namespace

TEST_F(VerifyTypedAstTest, ValidMinimalTreePasses) {
    const TypeId i32 = m_types->read().getType(type::Int32);
    const TypeId b = m_types->read().getType(type::Bool);
    const TypeId sig = m_types->interner().getOrCreateFunctionType(i32, {i32});

    auto lit = intLit();
    static_cast<Literal&>(*lit).typeState = q(i32);

    auto var = std::make_shared<VarDecl>("x", nullptr, lit);
    var->inferredType = q(i32);

    auto add = std::make_shared<Binary>(ParserToken::Kind::MathOp, std::make_shared<IdentName>("x"), std::make_shared<IdentName>("y"));
    add->m_op = BinaryOp::Add;
    add->resultType = q(i32);
    add->m_overflowCheck = true;

    auto cmp = std::make_shared<Binary>(ParserToken::Kind::CompareOp, std::make_shared<IdentName>("x"), std::make_shared<IdentName>("y"));
    cmp->m_op = BinaryOp::TypeInherits;
    cmp->resultType = q(b);
    cmp->m_typeCheck = TypeCheckPlan::folded(true);

    auto call = std::make_shared<CallExpr>(ParserToken::Kind::CallExpr, std::make_shared<IdentName>("f"));
    call->m_args = std::vector<AstNodePtr>{std::make_shared<IdentName>("x")};
    call->selection.callee = syntheticDeclId(0x1234u, "test.function");
    call->selection.effectiveSignature = sig;
    call->selection.axes = CallAxes{};
    {
        CallableOverload record;
        record.decl = call->selection.callee;
        record.signature = sig;
        m_types->callables().add(std::move(record));
    }
    call->callResolution.setArgumentCasts({i32});
    call->callResolution.setTemplateArguments({i32});

    auto ref = std::make_shared<RefMakeExpr>(ParserToken::Kind::RefMakeExpr);
    ref->m_resultType = q(i32);

    // `co_await` — выражение: тип результата материализует семантика (awaitedTypeOf операнда).
    auto awaited = std::make_shared<AwaitExpr>();
    awaited->m_value = std::make_shared<IdentName>("task");
    awaited->resultType = q(i32);

    auto destr = std::make_shared<DestructureDecl>();
    destr->m_source = std::make_shared<IdentName>("d");
    destr->m_sourceType = q(i32);

    EXPECT_EQ(verify({lit, var, add, cmp, call, ref, awaited, destr}), std::nullopt);
}

TEST_F(VerifyTypedAstTest, ResolvedOperatorWithCalleePasses) {
    const TypeId i32 = m_types->read().getType(type::Int32);
    const TypeId sig = m_types->interner().getOrCreateFunctionType(i32, {i32});
    auto add = std::make_shared<Binary>(ParserToken::Kind::MathOp, std::make_shared<IdentName>("x"), std::make_shared<IdentName>("y"));
    add->m_op = BinaryOp::Add;
    add->resultType = q(i32);
    add->m_overflowCheck = false;
    add->selection.callee = syntheticDeclId(0x1234u, "test.operator");
    add->selection.effectiveSignature = sig;
    add->selection.methodOwner = i32;
    add->selection.axes = CallAxes{CallSyntax::kDirect, CallCalleeKind::kOperator};
    add->callResolution.setArgumentCasts({i32});
    EXPECT_EQ(verify({add}), std::nullopt);
}

TEST_F(VerifyTypedAstTest, ResolvedOperatorWithoutCalleeFails) {
    const TypeId i32 = m_types->read().getType(type::Int32);
    const TypeId sig = m_types->interner().getOrCreateFunctionType(i32, {i32});
    auto add = std::make_shared<Binary>(ParserToken::Kind::MathOp, std::make_shared<IdentName>("x"), std::make_shared<IdentName>("y"));
    add->m_op = BinaryOp::Add;
    add->resultType = q(i32);
    add->m_overflowCheck = false;
    add->selection.effectiveSignature = sig;
    add->selection.axes = CallAxes{CallSyntax::kDirect, CallCalleeKind::kOperator};
    add->callResolution.setArgumentCasts({i32});
    const auto failure = verify({add});
    ASSERT_TRUE(failure.has_value());
    EXPECT_NE(failure->find("selection.callee"), std::string::npos);
}

TEST_F(VerifyTypedAstTest, OperatorCallWithoutCalleeFails) {
    const TypeId i32 = m_types->read().getType(type::Int32);
    auto call = std::make_shared<CallExpr>(ParserToken::Kind::CallExpr, std::make_shared<IdentName>("obj"));
    call->selection.effectiveSignature = m_types->interner().getOrCreateFunctionType(i32, {});
    call->selection.axes = CallAxes{CallSyntax::kDirect, CallCalleeKind::kOperator};
    const auto failure = verify({call});
    ASSERT_TRUE(failure.has_value());
    EXPECT_NE(failure->find("CallExpr::selection.callee"), std::string::npos);
}

TEST_F(VerifyTypedAstTest, RuntimeDispatchAlternativeWithoutCalleeFails) {
    const TypeId i32 = m_types->read().getType(type::Int32);
    auto call = std::make_shared<CallExpr>(ParserToken::Kind::CallExpr, std::make_shared<IdentName>("obj"));
    call->selection.callee = syntheticDeclId(0x1234u, "test.method");
    call->selection.axes = CallAxes{};
    call->runtimeDispatch.kind = RuntimeDispatchKind::kVariant;
    RuntimeDispatchAlternative alternative;
    alternative.alternative = i32;
    alternative.signature = m_types->interner().getOrCreateFunctionType(i32, {});
    call->runtimeDispatch.alternatives.push_back(alternative);
    const auto failure = verify({call});
    ASSERT_TRUE(failure.has_value());
    EXPECT_NE(failure->find("runtimeDispatch"), std::string::npos);
}

TEST_F(VerifyTypedAstTest, LambdaCaptureWithoutResolutionFails) {
    auto lambda = std::make_shared<FuncDecl>("_lambda_");
    lambda->m_captures = std::vector<AstNodePtr>{std::make_shared<Capture>("x")};
    const auto failure = verify({lambda});
    ASSERT_TRUE(failure.has_value());
    EXPECT_NE(failure->find("m_captures"), std::string::npos);
}

TEST_F(VerifyTypedAstTest, LambdaCaptureWithoutResultTypeFails) {
    auto source = std::make_shared<VarDecl>("x", nullptr, intLit());
    auto capture = std::make_shared<Capture>("x");
    capture->resolvedDecl = source.get();
    auto lambda = std::make_shared<FuncDecl>("_lambda_");
    lambda->m_captures = std::vector<AstNodePtr>{capture};
    const auto failure = verify({lambda});
    ASSERT_TRUE(failure.has_value());
    EXPECT_NE(failure->find("result type"), std::string::npos);
}

TEST_F(VerifyTypedAstTest, LambdaCaptureFactsPass) {
    const TypeId i32 = m_types->read().getType(type::Int32);
    auto source = std::make_shared<VarDecl>("x", nullptr, intLit());
    auto capture = std::make_shared<Capture>("x");
    capture->resolvedDecl = source.get();
    capture->resultType = q(i32);
    auto lambda = std::make_shared<FuncDecl>("_lambda_");
    lambda->m_captures = std::vector<AstNodePtr>{capture};
    EXPECT_EQ(verify({lambda}), std::nullopt);
}

TEST_F(VerifyTypedAstTest, AwaitWithoutResultTypeFails) {
    auto awaited = std::make_shared<AwaitExpr>();
    awaited->m_value = std::make_shared<IdentName>("task"); // результат ожидания не материализован
    const auto failure = verify({awaited});
    ASSERT_TRUE(failure.has_value());
    EXPECT_NE(failure->find("AwaitExpr::resultType"), std::string::npos);
}

TEST_F(VerifyTypedAstTest, VarDeclWithoutInferredTypeFails) {
    auto var = std::make_shared<VarDecl>("x", nullptr, intLit()); // inferredType не задан
    const auto failure = verify({var});
    ASSERT_TRUE(failure.has_value());
    EXPECT_NE(failure->find("VarDecl::inferredType"), std::string::npos);
}

TEST_F(VerifyTypedAstTest, TypedForwardVarDeclIsExempt) {
    auto typeNode = std::make_shared<IdentName>("Int32");
    auto var = std::make_shared<VarDecl>("x", typeNode, nullptr); // x:Int32 := ...;
    EXPECT_EQ(verify({var}), std::nullopt);
}

TEST_F(VerifyTypedAstTest, TypeCheckWithoutFoldFails) {
    auto cmp = std::make_shared<Binary>(ParserToken::Kind::CompareOp, std::make_shared<IdentName>("x"), std::make_shared<IdentName>("y"));
    cmp->m_op = BinaryOp::TypeInherits;
    cmp->resultType = q(m_types->read().getType(type::Bool));
    const auto failure = verify({cmp});
    ASSERT_TRUE(failure.has_value());
    EXPECT_NE(failure->find("m_typeCheck"), std::string::npos);
}

TEST_F(VerifyTypedAstTest, OverflowWithoutClassificationFails) {
    auto add = std::make_shared<Binary>(ParserToken::Kind::MathOp, std::make_shared<IdentName>("x"), std::make_shared<IdentName>("y"));
    add->m_op = BinaryOp::Add;
    add->resultType = q(m_types->read().getType(type::Int32));
    const auto failure = verify({add});
    ASSERT_TRUE(failure.has_value());
    EXPECT_NE(failure->find("m_overflowCheck"), std::string::npos);
}

TEST_F(VerifyTypedAstTest, CallArgCastsSizeMismatchFails) {
    auto call = std::make_shared<CallExpr>(ParserToken::Kind::CallExpr, std::make_shared<IdentName>("f"));
    call->m_args = std::vector<AstNodePtr>{std::make_shared<IdentName>("a"), std::make_shared<IdentName>("b")};
    call->selection.callee = syntheticDeclId(0x1234u, "test.function");
    call->selection.axes = CallAxes{};
    call->callResolution.setArgumentCasts({m_types->read().getType(type::Int32)});
    const auto failure = verify({call});
    ASSERT_TRUE(failure.has_value());
    EXPECT_NE(failure->find("argumentCasts"), std::string::npos);
}

TEST_F(VerifyTypedAstTest, UnregisteredCalleeFails) {
    const TypeId i32 = m_types->read().getType(type::Int32);
    auto call = std::make_shared<CallExpr>(ParserToken::Kind::CallExpr, std::make_shared<IdentName>("f"));
    call->selection.callee = syntheticDeclId(0x1234u, "test.unregistered");
    call->selection.effectiveSignature = m_types->interner().getOrCreateFunctionType(i32, {});
    call->selection.axes = CallAxes{};
    const auto failure = verify({call});
    ASSERT_TRUE(failure.has_value());
    EXPECT_NE(failure->find("not registered as Callable"), std::string::npos);
}

TEST_F(VerifyTypedAstTest, CallWithoutCalleeFails) {
    const TypeId i32 = m_types->read().getType(type::Int32);
    auto call = std::make_shared<CallExpr>(ParserToken::Kind::CallExpr, std::make_shared<IdentName>("f"));
    call->selection.effectiveSignature = m_types->interner().getOrCreateFunctionType(i32, {});
    call->selection.axes = CallAxes{};
    const auto failure = verify({call});
    ASSERT_TRUE(failure.has_value());
    EXPECT_NE(failure->find("CallExpr::selection.callee"), std::string::npos);
}

TEST_F(VerifyTypedAstTest, DeclaredConversionWithoutCalleeFails) {
    auto neg = std::make_shared<Binary>(ParserToken::Kind::LogicalOp, nullptr, std::make_shared<IdentName>("x"));
    neg->m_op = BinaryOp::LogicalNot;
    neg->selection.axes = CallAxes{CallSyntax::kDirect, CallCalleeKind::kConversion};
    const auto failure = verify({neg});
    ASSERT_TRUE(failure.has_value());
    EXPECT_NE(failure->find("selection.callee"), std::string::npos);
}

TEST_F(VerifyTypedAstTest, CallSignatureMustBeFunctionType) {
    auto call = std::make_shared<CallExpr>(ParserToken::Kind::CallExpr, std::make_shared<IdentName>("f"));
    call->selection.effectiveSignature = m_types->read().getType(type::Int32); // не функциональный тип
    const auto failure = verify({call});
    ASSERT_TRUE(failure.has_value());
    EXPECT_NE(failure->find("selection.effectiveSignature"), std::string::npos);
}

TEST_F(VerifyTypedAstTest, CallTemplateArgumentsInvalidFails) {
    auto call = std::make_shared<CallExpr>(ParserToken::Kind::CallExpr, std::make_shared<IdentName>("f"));
    call->selection.axes = CallAxes{CallSyntax::kDirect, CallCalleeKind::kAggregate};
    call->callResolution.setTemplateArguments({INVALID_TYPE_ID});
    const auto failure = verify({call});
    ASSERT_TRUE(failure.has_value());
    EXPECT_NE(failure->find("templateArguments"), std::string::npos);
}

TEST_F(VerifyTypedAstTest, AggregateCallWithCalleeFails) {
    auto call = std::make_shared<CallExpr>(ParserToken::Kind::CallExpr, std::make_shared<IdentName>("T"));
    call->selection.callee = syntheticDeclId(0x1234u, "test.aggregate");
    call->selection.axes = CallAxes{CallSyntax::kDirect, CallCalleeKind::kAggregate};
    const auto failure = verify({call});
    ASSERT_TRUE(failure.has_value());
    EXPECT_NE(failure->find("kAggregate"), std::string::npos);
}

TEST_F(VerifyTypedAstTest, QualifiedStaticWithoutOwnerFails) {
    const TypeId i32 = m_types->read().getType(type::Int32);
    const TypeId sig = m_types->interner().getOrCreateFunctionType(i32, {});
    auto call = std::make_shared<CallExpr>(ParserToken::Kind::CallExpr, std::make_shared<IdentName>("C::make"));
    call->selection.callee = syntheticDeclId(0x1234u, "test.static");
    call->selection.effectiveSignature = sig;
    call->selection.axes = CallAxes{CallSyntax::kQualifiedStatic, CallCalleeKind::kFunction};
    {
        CallableOverload record;
        record.decl = call->selection.callee;
        record.signature = sig;
        m_types->callables().add(std::move(record));
    }
    const auto failure = verify({call});
    ASSERT_TRUE(failure.has_value());
    EXPECT_NE(failure->find("methodOwner"), std::string::npos);
}

TEST_F(VerifyTypedAstTest, IndirectCallWithoutCalleeIsValid) {
    const TypeId i32 = m_types->read().getType(type::Int32);
    auto call = std::make_shared<CallExpr>(ParserToken::Kind::CallExpr, std::make_shared<IdentName>("f"));
    call->selection.effectiveSignature = m_types->interner().getOrCreateFunctionType(i32, {});
    call->selection.axes = CallAxes{CallSyntax::kDirect, CallCalleeKind::kIndirect};
    EXPECT_EQ(verify({call}), std::nullopt);
}

TEST_F(VerifyTypedAstTest, CallExplicitTemplateArgsRequiredWithoutArgsFails) {
    auto call = std::make_shared<CallExpr>(ParserToken::Kind::CallExpr, std::make_shared<IdentName>("f"));
    call->selection.axes = CallAxes{CallSyntax::kDirect, CallCalleeKind::kAggregate};
    call->callResolution.setExplicitTemplateArgsRequired(true);
    const auto failure = verify({call});
    ASSERT_TRUE(failure.has_value());
    EXPECT_NE(failure->find("templateArguments"), std::string::npos);
}

TEST_F(VerifyTypedAstTest, CallNativeOverloadResolvedWithoutSignatureFails) {
    auto call = std::make_shared<CallExpr>(ParserToken::Kind::CallExpr, std::make_shared<IdentName>("f"));
    call->selection.axes = CallAxes{CallSyntax::kDirect, CallCalleeKind::kAggregate};
    call->callResolution.setNativeOverloadResolved(true);
    const auto failure = verify({call});
    ASSERT_TRUE(failure.has_value());
    EXPECT_NE(failure->find("nativeOverloadResolved"), std::string::npos);
}

TEST_F(VerifyTypedAstTest, CallBoundArgumentNullValueFails) {
    auto call = std::make_shared<CallExpr>(ParserToken::Kind::CallExpr, std::make_shared<IdentName>("f"));
    call->selection.axes = CallAxes{};
    call->callResolution.setBoundArguments(std::vector<BoundArgument>{BoundArgument{nullptr, DeclId{}}});
    const auto failure = verify({call});
    ASSERT_TRUE(failure.has_value());
    EXPECT_NE(failure->find("boundArguments"), std::string::npos);
}

TEST_F(VerifyTypedAstTest, RefTakeArgumentCastsMismatchFails) {
    auto take = std::make_shared<RefTakeExpr>(ParserToken::Kind::RefTakeExpr);
    take->selection.axes = CallAxes{CallSyntax::kDirect, CallCalleeKind::kOperator};
    const auto failure = verify({take});
    ASSERT_TRUE(failure.has_value());
    EXPECT_NE(failure->find("argumentCasts"), std::string::npos);
}

TEST_F(VerifyTypedAstTest, DictLiteralArgumentCastsSizeMismatchFails) {
    const TypeId i32 = m_types->read().getType(type::Int32);
    auto dict = std::make_shared<DictLiteralNode>(ParserToken::Kind::DictLiteral);
    dict->selection.callee = syntheticDeclId(0x1234u, "test.ctor");
    dict->selection.effectiveSignature = m_types->interner().getOrCreateFunctionType(i32, {i32});
    dict->callResolution.setArgumentCasts({i32, i32});
    const auto failure = verify({dict});
    ASSERT_TRUE(failure.has_value());
    EXPECT_NE(failure->find("DictLiteralNode::argumentCasts"), std::string::npos);
}

} // namespace trust
