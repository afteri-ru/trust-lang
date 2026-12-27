// test/unit/semantic/arg_casts_test.cpp
// Материализация целей неявных конверсий: семантика записывает argumentCasts по выбранной
// сигнатуре, кодоген только печатает (CallExpr - аргументы, Binary - операнды оператора).
// Параметр `:Any` даёт цель `Any` (эмиттер строит носитель с точным trust-тегом), параметр Auto —
// INVALID (приводить некуда).
#include "semantic/typer/arg_casts.hpp"
#include "semantic/typer/call_binding.hpp"
#include "semantic/typer/call_resolver.hpp"
#include "ast/value_slots.hpp"
#include "ast/ast_nodes.hpp"
#include "ast/binary_op.hpp"
#include "diag/diag.hpp"
#include "session/context.hpp"
#include "types/type/data_payload.hpp"
#include "types/type_system.hpp"
#include "types/names.hpp"

#include <gtest/gtest.h>
#include <memory>
#include <vector>

namespace trust {

namespace {

class ArgCastsTest : public ::testing::Test {
  protected:
    void SetUp() override {
        m_types = std::make_unique<TypeSystem>(m_ctx.diag(), m_ctx.opts());
        m_ctx.setTypes(m_types.get());
    }

    Context m_ctx;
    std::unique_ptr<TypeSystem> m_types;
};

} // namespace

TEST_F(ArgCastsTest, CallCastsFollowResolvedSignatureAndTargetAny) {
    TypeSystem& reg = *m_types;
    const TypeId ret = reg.read().getType(type::Bool);
    const TypeId any = reg.read().getType(type_generic::Any);
    const TypeId sig = reg.interner().getOrCreateFunctionType(ret, {reg.read().getType(type::Int32), any});

    auto call = std::make_shared<CallExpr>(ParserToken::Kind::CallExpr, std::make_shared<IdentName>("f"));
    call->selection = rawCallSelection(DeclId{}, sig, CallAxes{}, INVALID_TYPE_ID);
    call->m_args = std::vector<AstNodePtr>{std::make_shared<IdentName>("a"), std::make_shared<IdentName>("b")};

    std::vector<AstNodePtr> roots{call};
    materializeArgCasts(roots, m_ctx);

    ASSERT_EQ(ast::callSiteOf(*call).argumentCasts().size(), 2u);
    EXPECT_EQ(ast::callSiteOf(*call).argumentCasts()[0], reg.read().getType(type::Int32));
    // Параметр `:Any` — цель `Any`: эмиттер конструирует НОСИТЕЛЬ с точным trust-тегом значения
    // (C++-приведение к носителю тег не выражает), поэтому INVALID здесь больше не ставится.
    EXPECT_EQ(ast::callSiteOf(*call).argumentCasts()[1], any);
}

TEST_F(ArgCastsTest, FreeOperatorMaterializesBothOperands) {
    TypeSystem& reg = *m_types;
    const TypeId ret = reg.read().getType(type::Bool);
    const TypeId i32 = reg.read().getType(type::Int32);
    const TypeId i64 = reg.read().getType(type::Int64);
    const TypeId sig = reg.interner().getOrCreateFunctionType(ret, {i32, i64});

    auto bin = std::make_shared<Binary>(ParserToken::Kind::CompareOp, std::make_shared<IdentName>("a"), std::make_shared<IdentName>("b"));
    bin->selection = rawCallSelection(DeclId{}, sig, CallAxes{CallSyntax::kDirect, CallCalleeKind::kOperator}, INVALID_TYPE_ID);

    std::vector<AstNodePtr> roots{bin};
    materializeArgCasts(roots, m_ctx);

    ASSERT_EQ(ast::callSiteOf(*bin).argumentCasts().size(), 2u);
    EXPECT_EQ(ast::callSiteOf(*bin).argumentCasts()[0], i32);
    EXPECT_EQ(ast::callSiteOf(*bin).argumentCasts()[1], i64);
}

TEST_F(ArgCastsTest, MemberOperatorMaterializesRightOperandOnly) {
    TypeSystem& reg = *m_types;
    const TypeId ret = reg.read().getType(type::Bool);
    const TypeId i64 = reg.read().getType(type::Int64);
    const TypeId sig = reg.interner().getOrCreateFunctionType(ret, {i64});

    auto bin = std::make_shared<Binary>(ParserToken::Kind::CompareOp, std::make_shared<IdentName>("a"), std::make_shared<IdentName>("b"));
    bin->selection = rawCallSelection(DeclId{}, sig, CallAxes{CallSyntax::kDirect, CallCalleeKind::kOperator}, i64);

    std::vector<AstNodePtr> roots{bin};
    materializeArgCasts(roots, m_ctx);

    ASSERT_EQ(ast::callSiteOf(*bin).argumentCasts().size(), 1u);
    EXPECT_EQ(ast::callSiteOf(*bin).argumentCasts()[0], i64);
}

TEST_F(ArgCastsTest, MemberIncDecIsNotMaterialized) {
    // Member `operator++()` не имеет явных параметров и эмитится emitIncDec, а не
    // emitOperatorDispatch: materializer не должен требовать форму binary-оператора.
    TypeSystem& reg = *m_types;
    const TypeId ret = reg.read().getType(type::Int32);
    const TypeId sig = reg.interner().getOrCreateFunctionType(ret, {});

    auto bin = std::make_shared<Binary>(ParserToken::Kind::IncDecOp, std::make_shared<IdentName>("x"), nullptr);
    bin->m_op = BinaryOp::PreIncrement;
    bin->selection = rawCallSelection(DeclId{}, sig, CallAxes{CallSyntax::kDirect, CallCalleeKind::kOperator}, INVALID_TYPE_ID);

    std::vector<AstNodePtr> roots{bin};
    materializeArgCasts(roots, m_ctx);

    EXPECT_TRUE(ast::callSiteOf(*bin).argumentCasts().empty());
}

TEST_F(ArgCastsTest, ExplicitInstanceReceiverIsSeparateFromBoundArguments) {
    auto call = std::make_shared<CallExpr>(ParserToken::Kind::CallExpr, std::make_shared<IdentName>("m"));
    AstNodePtr receiver = std::make_shared<IdentName>("x");
    AstNodePtr paramValue = std::make_shared<IdentName>("y");
    call->m_args.emplace();
    call->m_args->push_back(receiver);
    call->m_args->push_back(paramValue);
    // Получатель — синтаксический аргумент 0, в `boundArguments` его нет (там объявленные параметры).
    call->callResolution.setBoundArguments(std::vector<BoundArgument>{BoundArgument{paramValue.get(), DeclId{}}});
    call->selection = rawCallSelection(DeclId{}, INVALID_TYPE_ID, CallAxes{CallSyntax::kExplicitInstance, CallCalleeKind::kFunction}, INVALID_TYPE_ID);
    EXPECT_EQ(ast::explicitInstanceReceiver(*call), receiver.get());
    EXPECT_EQ(ast::argumentCount(*call), 1u);
    EXPECT_EQ(ast::argumentValueAt(*call, 0), paramValue.get());
    call->selection = rawCallSelection(DeclId{}, INVALID_TYPE_ID, CallAxes{}, INVALID_TYPE_ID);
    EXPECT_EQ(ast::explicitInstanceReceiver(*call), nullptr);
}

TEST_F(ArgCastsTest, BuildArgumentCastsUnifiesIdentityAndVariadic) {
    TypeSystem& reg = *m_types;
    const TypeId ret = reg.read().getType(type::Void);
    const TypeId i32 = reg.read().getType(type::Int32);
    const TypeId i64 = reg.read().getType(type::Int64);
    const TypeId sig = reg.interner().getOrCreateFunctionType(ret, {i32, i64}, reg.read().getType(type_generic::Auto));
    const auto* fd = reg.read().store().getTypeDataAs<FunctionTypeData>(sig);
    ASSERT_NE(fd, nullptr);

    // Identity-слот хранит сам тип параметра (единое представление для call/альтернатив [call.runtime-dispatch]).
    const std::vector<TypeId> casts = buildArgumentCasts(reg.read(), *fd, 3);
    ASSERT_EQ(casts.size(), 3u);
    EXPECT_EQ(casts[0], i32);
    EXPECT_EQ(casts[1], i64);
    EXPECT_EQ(casts[2], INVALID_TYPE_ID); // variadic-хвост `Auto` — без приведения

    // Сдвиг параметров (free-extension: получатель — параметр 0 сигнатуры).
    const std::vector<TypeId> offsetCasts = buildArgumentCasts(reg.read(), *fd, 2, /*paramOffset=*/1);
    ASSERT_EQ(offsetCasts.size(), 2u);
    EXPECT_EQ(offsetCasts[0], i64);
    EXPECT_EQ(offsetCasts[1], INVALID_TYPE_ID);
}

TEST_F(ArgCastsTest, CallCandidateSetKeepsOneRecordPerCandidate) {
    const TypeId sigs[] = {INVALID_TYPE_ID, INVALID_TYPE_ID};
    const CallCandidateSet set = callCandidatesFromSignatures(std::span<const TypeId>(sigs), /*templateAware=*/true);
    EXPECT_EQ(set.entries.size(), 2u);
    EXPECT_TRUE(set.entries[1].templateAware);
    EXPECT_EQ(set.entries[0].signature, INVALID_TYPE_ID);
    EXPECT_EQ(set.entries[1].signature, INVALID_TYPE_ID);
}

} // namespace trust
