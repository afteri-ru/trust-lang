#include "semantic/core/pass_runner.hpp"
#include "semantic/core/symbol_collector.hpp"
#include "symbols/symbol_index.hpp"
#include "ast/ast_nodes.hpp"
#include "ast/ident_name.hpp"
#include "ast/token_type.hpp"
#include "session/context.hpp"
#include "diag/diag.hpp"
#include "types/type_system.hpp"
#include "types/names.hpp"
#include "target/target.hpp"
#include "support/cpp_facts_test_util.hpp"
#include "syntax/term/term.h"
#include "utils/utils.hpp"
#include "gtest/gtest.h"

#include <algorithm>
#include <sstream>
#include <string>
#include <vector>

namespace trust {
namespace {

class SymbolCollectorTest : public ::testing::Test {
  protected:
    void SetUp() override {
        m_stream.str("");
        m_prev_err = setErrs(&m_stream);
        m_types = std::make_unique<TypeSystem>(m_ctx.diag(), m_ctx.opts());
        m_ctx.setTypes(m_types.get());
        test::installTargetFacts(m_ctx, m_target);
    }
    void TearDown() override { setErrs(m_prev_err); }

    std::ostream* m_prev_err = nullptr;
    std::ostringstream m_stream;
    Context m_ctx;
    std::unique_ptr<TypeSystem> m_types;
    TargetContract m_target;
};

TEST_F(SymbolCollectorTest, CollectsTypedAndInferred) {
    // x : Int32 := 42;  (явный тип)
    auto x = std::make_shared<VarDecl>(Term::Create(TermID::NAME, "x", {}, parser::token_type::NAME), std::make_shared<IdentType>("Int32"),
                                       std::make_shared<Literal>(ParserToken::Kind::IntLiteral, "42"));
    // y := 42;  (инференс)
    auto y = std::make_shared<VarDecl>(Term::Create(TermID::NAME, "y", {}, parser::token_type::NAME), nullptr,
                                       std::make_shared<Literal>(ParserToken::Kind::IntLiteral, "42"));

    std::vector<AstNodePtr> seq;
    seq.push_back(std::move(x));
    seq.push_back(std::move(y));

    SemanticPassRunner runner(m_ctx, *m_types);
    runner.run(seq);

    EXPECT_EQ(runner.analysis().symbols().globalSize(), 2u); // семантика обработала обе переменные

    const auto& idx = runner.analysis().state().symbolIndex();
    ASSERT_EQ(idx.size(), 2u);

    auto it = std::find_if(idx.begin(), idx.end(), [](const SymbolInfo& s) { return s.name == "x"; });
    ASSERT_NE(it, idx.end());
    EXPECT_EQ(it->typeName, "Int32");
    EXPECT_NE(it->type, INVALID_TYPE_ID);

    auto it2 = std::find_if(idx.begin(), idx.end(), [](const SymbolInfo& s) { return s.name == "y"; });
    ASSERT_NE(it2, idx.end());
    EXPECT_NE(it2->type, INVALID_TYPE_ID);
    EXPECT_FALSE(it2->typeName.empty());
}

TEST_F(SymbolCollectorTest, CollectsWithoutOptions) {
    // Модель семантики — продукт фазы: сбор идёт независимо от опций.
    auto x = std::make_shared<VarDecl>(Term::Create(TermID::NAME, "x", {}, parser::token_type::NAME), nullptr,
                                       std::make_shared<Literal>(ParserToken::Kind::IntLiteral, "42"));
    std::vector<AstNodePtr> seq;
    seq.push_back(std::move(x));
    SemanticPassRunner runner(m_ctx, *m_types);
    runner.run(seq);
    ASSERT_EQ(runner.analysis().state().symbolIndex().size(), 1u);
}

} // namespace
} // namespace trust
