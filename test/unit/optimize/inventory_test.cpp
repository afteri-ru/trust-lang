// test/unit/optimize/inventory_test.cpp
// Канонический аргумент вызова (зона `inventory`): `boundArguments` (порядок параметров, материализует
// семантика) имеет приоритет над синтаксическим `m_args`; `m_args` читается только без `boundArguments`.
#include "optimize/analysis/inventory.hpp"
#include "ast/ast_nodes.hpp"
#include "ast/value_slots.hpp"
#include "trust/type_state.hpp"
#include "gtest/gtest.h"

#include <memory>
#include <string>
#include <vector>

namespace trust {
namespace {

TEST(ArgumentValueAt, BoundArgsAreCanonicalParameterOrder) {
    CallExpr call(ParserToken::Kind::CallExpr, AstNodePtr{});
    auto first = std::make_shared<Literal>(ParserToken::Kind::IntLiteral, "1");
    auto second = std::make_shared<Literal>(ParserToken::Kind::IntLiteral, "2");
    call.callResolution.setBoundArguments(std::vector<BoundArgument>{BoundArgument{first.get(), {}}, BoundArgument{second.get(), {}}});
    EXPECT_EQ(ast::argumentValueAt(call, 0), first.get());
    EXPECT_EQ(ast::argumentValueAt(call, 1), second.get());
    // Хвостовой опущенный default: позиции нет — nullptr (позиция выбывает отдельно).
    EXPECT_EQ(ast::argumentValueAt(call, 2), nullptr);
}

TEST(ArgumentValueAt, FallsBackToSyntaxWithoutBinding) {
    CallExpr call(ParserToken::Kind::CallExpr, AstNodePtr{});
    auto value = std::make_shared<Literal>(ParserToken::Kind::IntLiteral, "7");
    call.m_args.emplace();
    call.m_args->push_back(std::make_shared<CallArgument>(std::string{}, value));
    call.m_args->push_back(std::make_shared<CallArgument>(std::string{"y"}, std::make_shared<Literal>(ParserToken::Kind::IntLiteral, "9")));
    const AstNodeBase* arg0 = ast::argumentValueAt(call, 0);
    ASSERT_NE(arg0, nullptr);
    EXPECT_EQ(arg0, value.get());
    EXPECT_NE(ast::argumentValueAt(call, 1), nullptr);
}

// Тип аргумента — проекция узла: отсутствие типа/аргумента даёт INVALID, материализованный тип
// значения читается как есть.
TEST(ArgumentTypeAt, DerivesTypeFromTheArgumentNode) {
    CallExpr call(ParserToken::Kind::CallExpr, AstNodePtr{});
    auto value = std::make_shared<Literal>(ParserToken::Kind::IntLiteral, "1");
    value->typeState = QualType::fromTypeId(TypeId::fromRaw(7));
    call.m_args.emplace();
    call.m_args->push_back(std::make_shared<CallArgument>(std::string{}, value));

    EXPECT_EQ(optimize::argumentTypeAt(call, 0), TypeId::fromRaw(7));
    EXPECT_EQ(optimize::argumentTypeAt(call, 1), INVALID_TYPE_ID);
}

} // namespace
} // namespace trust