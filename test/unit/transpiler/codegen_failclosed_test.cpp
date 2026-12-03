#include "transpiler/transpiler_test_fixture.hpp"

namespace trust {
namespace {

/// Контракт AST: параметр функции — ArgNode. Иной узел — ICE, а не молчаливая подстановка `Any`
/// (кодоген не подменяет отсутствующий факт, R9).
TEST_F(TranspilerTest, FunctionParameterNotArgNodeIsIce) {
    MapperFile input_file = m_ctx.source().addSource("param_contract.src", "func(x):Void := ;", true);
    MapperRange range(m_ctx.source().makeLoc(input_file, 1), m_ctx.source().makeLoc(input_file, 5));
    auto funcTerm = Term::Create(TermID::NAME, "func", range, parser::token_type::NAME);
    auto func = std::make_shared<FuncDecl>(std::move(funcTerm));
    func->m_params = std::vector<AstNodePtr>{};
    func->m_params->push_back(std::make_shared<Literal>(ParserToken::Kind::IntLiteral, "1"));
    func->m_type = std::make_shared<IdentType>("Void");

    std::vector<AstNodePtr> nodes;
    nodes.push_back(std::move(func));
    // HIR строится напрямую: тест адресует контракт эмиттера, а не lowering.
    HirModule hir(std::move(nodes));

    MapperFile out_idx = m_ctx.source().addOutput("failclosed_param.cpp", true);
    ASSERT_FALSE(out_idx.isInvalid());
    CppTranspiler gen(codegenServices(m_ctx));
    EXPECT_THROW(gen.generateToFile(hir, out_idx), std::exception);
}

/// Доступ к элементу словаря без ключа/индекса — ICE (раньше молча эмитился `.at(0)`).
TEST_F(TranspilerTest, DictElementAccessWithoutKeyIsIce) {
    auto access = std::make_shared<Binary>(ParserToken::Kind::ArrayAccess);

    std::vector<AstNodePtr> nodes;
    nodes.push_back(std::move(access));
    HirModule hir(std::move(nodes));

    MapperFile out_idx = m_ctx.source().addOutput("failclosed_dict.cpp", true);
    ASSERT_FALSE(out_idx.isInvalid());
    CppTranspiler gen(codegenServices(m_ctx));
    EXPECT_THROW(gen.generateToFile(hir, out_idx), std::exception);
}

/// Единственный механизм подстановки «имя функции → C++-значение» — ResultGuard: внешняя
/// привязка восстанавливается после выхода из вложенной (в т.ч. при вложенных guard'ах).
TEST_F(TranspilerTest, ResultGuardRestoresOuterBinding) {
    CppEmitContext ectx(codegenServices(m_ctx));
    ectx.m_result = ResultBinding{"outer", "c_outer"};
    {
        ResultGuard inner(ectx, "inner", "c_inner");
        EXPECT_EQ(ectx.m_result.name, "inner");
        EXPECT_EQ(ectx.m_result.cpp, "c_inner");
        {
            ResultGuard nested(ectx, "nested", "c_nested");
            EXPECT_EQ(ectx.m_result.name, "nested");
        }
        EXPECT_EQ(ectx.m_result.name, "inner");
    }
    EXPECT_EQ(ectx.m_result.name, "outer");
    EXPECT_EQ(ectx.m_result.cpp, "c_outer");
}

/// Лямбда с невыразимым типом возврата: диагностика есть, сигнатура без типа НЕ эмитится
/// (молчаливая подмена контракта запрещена).
TEST_F(TranspilerTest, LambdaWithoutResolvableReturnTypeEmitsNoSignature) {
    MapperFile input_file = m_ctx.source().addSource("lambda_ret.src", "[]() : NotAType := {};", true);
    MapperRange range(m_ctx.source().makeLoc(input_file, 1), m_ctx.source().makeLoc(input_file, 5));
    auto funcTerm = Term::Create(TermID::NAME, "lambda", range, parser::token_type::NAME);
    auto func = std::make_shared<FuncDecl>(std::move(funcTerm));
    func->m_captures = std::vector<AstNodePtr>{}; // isLambda(): лямбда-выражение в позиции значения
    func->m_type = std::make_shared<IdentType>("NotAType");

    std::vector<AstNodePtr> nodes;
    nodes.push_back(std::move(func));
    HirModule hir(std::move(nodes));

    MapperFile out_idx = m_ctx.source().addOutput("failclosed_lambda.cpp", true);
    ASSERT_FALSE(out_idx.isInvalid());
    CppTranspiler gen(codegenServices(m_ctx));
    gen.generateToFile(hir, out_idx);

    const std::string result = m_ctx.source().outputResult(out_idx);
    EXPECT_EQ(result.find(" -> "), std::string::npos) << "result: " << result;
    EXPECT_GT(m_ctx.diag().errorCount(), 0) << "unresolved return annotation must be diagnosed";
}

/// Один транспилятор — ровно одна единица эмиссии: повторный вызов дал бы устаревшие транзиентные
/// факты (`DeclFacts`/аккумуляторы), поэтому это ICE, а не второй прогон.
TEST_F(TranspilerTest, TranspilerEmitsExactlyOneUnit) {
    MapperFile input_file = m_ctx.source().addSource("one_unit.src", "x := 1;", true);
    MapperRange range(m_ctx.source().makeLoc(input_file, 1), m_ctx.source().makeLoc(input_file, 2));
    auto term = Term::Create(TermID::NAME, "x", range, parser::token_type::NAME);
    auto var = std::make_shared<VarDecl>(std::move(term), nullptr, std::make_shared<Literal>(ParserToken::Kind::IntLiteral, "1"));
    std::vector<AstNodePtr> seq;
    seq.push_back(std::move(var));

    SemanticPassRunner runner(m_ctx, *m_types);
    ASSERT_TRUE(runner.run(seq));

    MapperFile first_out = m_ctx.source().addOutput("one_unit_1.cpp", true);
    MapperFile second_out = m_ctx.source().addOutput("one_unit_2.cpp", true);
    ASSERT_FALSE(first_out.isInvalid());
    ASSERT_FALSE(second_out.isInvalid());

    CppTranspiler gen(codegenServices(m_ctx));
    gen.generateToFile(hirOf(seq), first_out);
    EXPECT_THROW(gen.generateToFile(hirOf(seq), second_out), std::exception);
}

} // namespace
} // namespace trust