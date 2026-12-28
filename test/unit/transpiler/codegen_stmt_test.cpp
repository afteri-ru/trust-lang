#include "transpiler/transpiler_test_fixture.hpp"
#include "support/test_decl_ids.hpp"

namespace trust {
TEST_F(TranspilerTest, GenerateSemicolonStmtSimpleAssign) {

    MapperFile input_file = m_ctx.source().addSource("test.src", "x := 0; x = 5;", true);
    MapperRange range(m_ctx.source().makeLoc(input_file, 9), m_ctx.source().makeLoc(input_file, 15));

    auto opTerm = Term::Create(TermID::ASSIGN, "=", range, parser::token_type::END);
    auto b = std::make_shared<Binary>(ParserToken::Kind::AssignOp, std::move(opTerm));
    b->m_left = std::make_shared<IdentName>("x");
    b->m_right = std::make_shared<Literal>(ParserToken::Kind::IntLiteral, "5");
    std::vector<AstNodePtr> seq;
    auto xTerm =
        Term::Create(TermID::NAME, "x", MapperRange(m_ctx.source().makeLoc(input_file, 1), m_ctx.source().makeLoc(input_file, 8)), parser::token_type::NAME);
    seq.push_back(std::make_shared<VarDecl>(std::move(xTerm), nullptr, std::make_shared<Literal>(ParserToken::Kind::IntLiteral, "0")));
    seq.push_back(std::move(b));

    SemanticPassRunner runner(m_ctx, *m_types);
    ASSERT_TRUE(test::runTestSemantic(runner, seq, "\\unit-codegen-stmt"));

    MapperFile out_idx = m_ctx.source().addOutput("test_assign.cpp", true);
    ASSERT_FALSE(out_idx.isInvalid());

    CppTranspiler gen(codegenServices(m_ctx));
    gen.generateToFile(hirOf(seq), out_idx);

    std::string result = m_ctx.source().outputResult(out_idx);
    EXPECT_TRUE(result.find("x = 5;") != std::string::npos) << "result: " << result;

    auto* reader = m_ctx.source().toReader();
    ASSERT_NE(reader, nullptr);
}

/// Test: call expression as var initializer (x := foo(1, 2) → std::any x = foo(1, 2);)
TEST_F(TranspilerTest, GenerateCallExprInInitializer) {
    MapperFile input_file = m_ctx.source().addSource("test.src", "foo := 0; x := foo(1, 2);", true);
    MapperRange fooRange(m_ctx.source().makeLoc(input_file, 1), m_ctx.source().makeLoc(input_file, 8));
    MapperRange xRange(m_ctx.source().makeLoc(input_file, 9), m_ctx.source().makeLoc(input_file, 22));

    // foo := 0 - чтобы вызов foo(...) имел объявление (semantic lookup).
    auto fooTerm = Term::Create(TermID::NAME, "foo", fooRange, parser::token_type::NAME);
    auto fooVar = std::make_shared<VarDecl>(std::move(fooTerm), nullptr, std::make_shared<Literal>(ParserToken::Kind::IntLiteral, "0"));

    // x := foo(1, 2) - инициализатор - CallExpr.
    auto callee = std::make_shared<IdentName>("foo");
    auto callTerm = Term::Create(TermID::NAME, "foo", xRange, parser::token_type::NAME);
    auto call = std::make_shared<CallExpr>(ParserToken::Kind::CallExpr, std::move(callee));
    call->m_args = std::vector<AstNodePtr>{
        std::make_shared<Literal>(ParserToken::Kind::IntLiteral, "1"),
        std::make_shared<Literal>(ParserToken::Kind::IntLiteral, "2"),
    };

    auto xTerm = Term::Create(TermID::NAME, "x", xRange, parser::token_type::NAME);
    auto xVar = std::make_shared<VarDecl>(std::move(xTerm), nullptr, std::move(call));

    std::vector<AstNodePtr> seq;
    seq.push_back(std::move(fooVar));
    seq.push_back(std::move(xVar));

    SemanticPassRunner runner(m_ctx, *m_types);
    ASSERT_TRUE(test::runTestSemantic(runner, seq, "\\unit-codegen-stmt"));

    MapperFile out_idx = m_ctx.source().addOutput("test_call.cpp", true);
    ASSERT_FALSE(out_idx.isInvalid());

    CppTranspiler gen(codegenServices(m_ctx));
    gen.generateToFile(hirOf(seq), out_idx);

    std::string result = m_ctx.source().outputResult(out_idx);
    EXPECT_TRUE(result.find("foo(1, 2)") != std::string::npos) << "result: " << result;
}
/// Test: expression statement with compound addition (x += 3 → checked __builtin_add_overflow;
/// default -foverflow-check по типу приёмника).

TEST_F(TranspilerTest, GenerateSemicolonStmtCompoundAdd) {

    MapperFile input_file = m_ctx.source().addSource("test.src", "x := 0; x += 3;", true);
    MapperRange range(m_ctx.source().makeLoc(input_file, 9), m_ctx.source().makeLoc(input_file, 16));

    auto opTerm = Term::Create(TermID::ASSIGN, "+=", range, parser::token_type::END);
    auto b = std::make_shared<Binary>(ParserToken::Kind::AssignOp, std::move(opTerm));
    b->m_left = std::make_shared<IdentName>("x");
    b->m_right = std::make_shared<Literal>(ParserToken::Kind::IntLiteral, "3");
    std::vector<AstNodePtr> seq;
    auto xTerm =
        Term::Create(TermID::NAME, "x", MapperRange(m_ctx.source().makeLoc(input_file, 1), m_ctx.source().makeLoc(input_file, 8)), parser::token_type::NAME);
    seq.push_back(std::make_shared<VarDecl>(std::move(xTerm), nullptr, std::make_shared<Literal>(ParserToken::Kind::IntLiteral, "0")));
    seq.push_back(std::move(b));

    SemanticPassRunner runner(m_ctx, *m_types);
    ASSERT_TRUE(test::runTestSemantic(runner, seq, "\\unit-codegen-stmt"));

    MapperFile out_idx = m_ctx.source().addOutput("test_add.cpp", true);
    ASSERT_FALSE(out_idx.isInvalid());

    CppTranspiler gen(codegenServices(m_ctx));
    gen.generateToFile(hirOf(seq), out_idx);

    std::string result = m_ctx.source().outputResult(out_idx);
    EXPECT_TRUE(result.find("__builtin_add_overflow(x, 3, &x)") != std::string::npos) << "result: " << result;

    auto* reader = m_ctx.source().toReader();
    ASSERT_NE(reader, nullptr);
}

/// Test: expression statement with compound subtraction (x -= 3 → x -= 3;)
TEST_F(TranspilerTest, GenerateSemicolonStmtCompoundSub) {

    MapperFile input_file = m_ctx.source().addSource("test.src", "x := 0; x -= 3;", true);
    MapperRange range(m_ctx.source().makeLoc(input_file, 9), m_ctx.source().makeLoc(input_file, 16));

    auto opTerm = Term::Create(TermID::ASSIGN, "-=", range, parser::token_type::END);
    auto b = std::make_shared<Binary>(ParserToken::Kind::AssignOp, std::move(opTerm));
    b->m_left = std::make_shared<IdentName>("x");
    b->m_right = std::make_shared<Literal>(ParserToken::Kind::IntLiteral, "3");
    std::vector<AstNodePtr> seq;
    auto xTerm =
        Term::Create(TermID::NAME, "x", MapperRange(m_ctx.source().makeLoc(input_file, 1), m_ctx.source().makeLoc(input_file, 8)), parser::token_type::NAME);
    seq.push_back(std::make_shared<VarDecl>(std::move(xTerm), nullptr, std::make_shared<Literal>(ParserToken::Kind::IntLiteral, "0")));
    seq.push_back(std::move(b));

    SemanticPassRunner runner(m_ctx, *m_types);
    ASSERT_TRUE(test::runTestSemantic(runner, seq, "\\unit-codegen-stmt"));

    MapperFile out_idx = m_ctx.source().addOutput("test_sub.cpp", true);
    ASSERT_FALSE(out_idx.isInvalid());

    CppTranspiler gen(codegenServices(m_ctx));
    gen.generateToFile(hirOf(seq), out_idx);

    std::string result = m_ctx.source().outputResult(out_idx);
    EXPECT_TRUE(result.find("__builtin_sub_overflow(x, 3, &x)") != std::string::npos) << "result: " << result;

    auto* reader = m_ctx.source().toReader();
    ASSERT_NE(reader, nullptr);
}

/// Test: expression statement with compound multiplication
TEST_F(TranspilerTest, GenerateSemicolonStmtCompoundMul) {

    MapperFile input_file = m_ctx.source().addSource("test.src", "x := 0; x *= 3;", true);
    MapperRange range(m_ctx.source().makeLoc(input_file, 9), m_ctx.source().makeLoc(input_file, 16));

    auto opTerm = Term::Create(TermID::ASSIGN, "*=", range, parser::token_type::END);
    auto b = std::make_shared<Binary>(ParserToken::Kind::AssignOp, std::move(opTerm));
    b->m_left = std::make_shared<IdentName>("x");
    b->m_right = std::make_shared<Literal>(ParserToken::Kind::IntLiteral, "3");
    std::vector<AstNodePtr> seq;
    auto xTerm =
        Term::Create(TermID::NAME, "x", MapperRange(m_ctx.source().makeLoc(input_file, 1), m_ctx.source().makeLoc(input_file, 8)), parser::token_type::NAME);
    seq.push_back(std::make_shared<VarDecl>(std::move(xTerm), nullptr, std::make_shared<Literal>(ParserToken::Kind::IntLiteral, "0")));
    seq.push_back(std::move(b));

    SemanticPassRunner runner(m_ctx, *m_types);
    ASSERT_TRUE(test::runTestSemantic(runner, seq, "\\unit-codegen-stmt"));

    MapperFile out_idx = m_ctx.source().addOutput("test_mul.cpp", true);
    ASSERT_FALSE(out_idx.isInvalid());

    CppTranspiler gen(codegenServices(m_ctx));
    gen.generateToFile(hirOf(seq), out_idx);

    std::string result = m_ctx.source().outputResult(out_idx);
    EXPECT_TRUE(result.find("__builtin_mul_overflow(x, 3, &x)") != std::string::npos) << "result: " << result;

    auto* reader = m_ctx.source().toReader();
    ASSERT_NE(reader, nullptr);
}

/// Test: expression statement with compound division
TEST_F(TranspilerTest, GenerateSemicolonStmtCompoundDiv) {

    MapperFile input_file = m_ctx.source().addSource("test.src", "x := 0; x /= 3;", true);
    MapperRange range(m_ctx.source().makeLoc(input_file, 9), m_ctx.source().makeLoc(input_file, 16));

    auto opTerm = Term::Create(TermID::ASSIGN, "/=", range, parser::token_type::END);
    auto b = std::make_shared<Binary>(ParserToken::Kind::AssignOp, std::move(opTerm));
    b->m_left = std::make_shared<IdentName>("x");
    b->m_right = std::make_shared<Literal>(ParserToken::Kind::IntLiteral, "3");
    std::vector<AstNodePtr> seq;
    auto xTerm =
        Term::Create(TermID::NAME, "x", MapperRange(m_ctx.source().makeLoc(input_file, 1), m_ctx.source().makeLoc(input_file, 8)), parser::token_type::NAME);
    seq.push_back(std::make_shared<VarDecl>(std::move(xTerm), nullptr, std::make_shared<Literal>(ParserToken::Kind::IntLiteral, "0")));
    seq.push_back(std::move(b));

    SemanticPassRunner runner(m_ctx, *m_types);
    ASSERT_TRUE(test::runTestSemantic(runner, seq, "\\unit-codegen-stmt"));

    MapperFile out_idx = m_ctx.source().addOutput("test_div.cpp", true);
    ASSERT_FALSE(out_idx.isInvalid());

    CppTranspiler gen(codegenServices(m_ctx));
    gen.generateToFile(hirOf(seq), out_idx);

    std::string result = m_ctx.source().outputResult(out_idx);
    EXPECT_TRUE(result.find("x /= 3;") != std::string::npos) << "result: " << result;

    auto* reader = m_ctx.source().toReader();
    ASSERT_NE(reader, nullptr);
}

/// Test: expression statement with compound remainder
TEST_F(TranspilerTest, GenerateSemicolonStmtCompoundRem) {

    MapperFile input_file = m_ctx.source().addSource("test.src", "x := 0; x %= 3;", true);
    MapperRange range(m_ctx.source().makeLoc(input_file, 9), m_ctx.source().makeLoc(input_file, 16));

    auto opTerm = Term::Create(TermID::ASSIGN, "%=", range, parser::token_type::END);
    auto b = std::make_shared<Binary>(ParserToken::Kind::AssignOp, std::move(opTerm));
    b->m_left = std::make_shared<IdentName>("x");
    b->m_right = std::make_shared<Literal>(ParserToken::Kind::IntLiteral, "3");
    std::vector<AstNodePtr> seq;
    auto xTerm =
        Term::Create(TermID::NAME, "x", MapperRange(m_ctx.source().makeLoc(input_file, 1), m_ctx.source().makeLoc(input_file, 8)), parser::token_type::NAME);
    seq.push_back(std::make_shared<VarDecl>(std::move(xTerm), nullptr, std::make_shared<Literal>(ParserToken::Kind::IntLiteral, "0")));
    seq.push_back(std::move(b));

    SemanticPassRunner runner(m_ctx, *m_types);
    ASSERT_TRUE(test::runTestSemantic(runner, seq, "\\unit-codegen-stmt"));

    MapperFile out_idx = m_ctx.source().addOutput("test_rem.cpp", true);
    ASSERT_FALSE(out_idx.isInvalid());

    CppTranspiler gen(codegenServices(m_ctx));
    gen.generateToFile(hirOf(seq), out_idx);

    std::string result = m_ctx.source().outputResult(out_idx);
    // `%=` защищён от нулевого делителя (единый классификатор `runtimeCheckOf`) — форма та же,
    // что у `//=`; сообщение различает остаток от деления.
    EXPECT_TRUE(result.find("x = ([&]{ int64_t __l = static_cast<int64_t>(x);") != std::string::npos) << "result: " << result;
    EXPECT_TRUE(result.find("integer remainder by zero") != std::string::npos) << "result: " << result;
    EXPECT_TRUE(result.find("return __l % __r; }())") != std::string::npos) << "result: " << result;

    auto* reader = m_ctx.source().toReader();
    ASSERT_NE(reader, nullptr);
}

/// Test: integer division operator // → static_cast<int64_t>(x) / static_cast<int64_t>(y)
TEST_F(TranspilerTest, GenerateExprIntDiv) {

    MapperFile input_file = m_ctx.source().addSource("test.src", "x := 0; x // 3;", true);
    MapperRange range(m_ctx.source().makeLoc(input_file, 9), m_ctx.source().makeLoc(input_file, 16));

    auto opTerm = Term::Create(TermID::OP_MATH, "//", range, parser::token_type::END);
    auto b = std::make_shared<Binary>(ParserToken::Kind::MathOp, std::move(opTerm));
    b->m_left = std::make_shared<IdentName>("x");
    b->m_right = std::make_shared<Literal>(ParserToken::Kind::IntLiteral, "3");
    std::vector<AstNodePtr> seq;
    auto xTerm =
        Term::Create(TermID::NAME, "x", MapperRange(m_ctx.source().makeLoc(input_file, 1), m_ctx.source().makeLoc(input_file, 8)), parser::token_type::NAME);
    seq.push_back(std::make_shared<VarDecl>(std::move(xTerm), nullptr, std::make_shared<Literal>(ParserToken::Kind::IntLiteral, "0")));
    seq.push_back(std::move(b));

    SemanticPassRunner runner(m_ctx, *m_types);
    ASSERT_TRUE(test::runTestSemantic(runner, seq, "\\unit-codegen-stmt"));

    MapperFile out_idx = m_ctx.source().addOutput("test_intdiv.cpp", true);
    ASSERT_FALSE(out_idx.isInvalid());

    CppTranspiler gen(codegenServices(m_ctx));
    gen.generateToFile(hirOf(seq), out_idx);

    std::string result = m_ctx.source().outputResult(out_idx);
    EXPECT_TRUE(result.find("int64_t __l = static_cast<int64_t>(x)") != std::string::npos) << "result: " << result;
    EXPECT_TRUE(result.find("return __l / __r;") != std::string::npos) << "result: " << result;

    auto* reader = m_ctx.source().toReader();
    ASSERT_NE(reader, nullptr);
}

/// Test: compound integer division //= → x = static_cast<int64_t>(x) / y
TEST_F(TranspilerTest, GenerateSemicolonStmtCompoundIntDiv) {

    MapperFile input_file = m_ctx.source().addSource("test.src", "x := 0; x //= 3;", true);
    MapperRange range(m_ctx.source().makeLoc(input_file, 9), m_ctx.source().makeLoc(input_file, 17));

    auto opTerm = Term::Create(TermID::ASSIGN, "//=", range, parser::token_type::END);
    auto b = std::make_shared<Binary>(ParserToken::Kind::AssignOp, std::move(opTerm));
    b->m_left = std::make_shared<IdentName>("x");
    b->m_right = std::make_shared<Literal>(ParserToken::Kind::IntLiteral, "3");
    std::vector<AstNodePtr> seq;
    auto xTerm =
        Term::Create(TermID::NAME, "x", MapperRange(m_ctx.source().makeLoc(input_file, 1), m_ctx.source().makeLoc(input_file, 8)), parser::token_type::NAME);
    seq.push_back(std::make_shared<VarDecl>(std::move(xTerm), nullptr, std::make_shared<Literal>(ParserToken::Kind::IntLiteral, "0")));
    seq.push_back(std::move(b));

    SemanticPassRunner runner(m_ctx, *m_types);
    ASSERT_TRUE(test::runTestSemantic(runner, seq, "\\unit-codegen-stmt"));

    MapperFile out_idx = m_ctx.source().addOutput("test_intdiv_assign.cpp", true);
    ASSERT_FALSE(out_idx.isInvalid());

    CppTranspiler gen(codegenServices(m_ctx));
    gen.generateToFile(hirOf(seq), out_idx);

    std::string result = m_ctx.source().outputResult(out_idx);
    EXPECT_TRUE(result.find("x = ([&]{ int64_t __l = static_cast<int64_t>(x)") != std::string::npos) << "result: " << result;
    EXPECT_TRUE(result.find("return __l / __r;") != std::string::npos) << "result: " << result;

    auto* reader = m_ctx.source().toReader();
    ASSERT_NE(reader, nullptr);
}

/// Test: function declaration with Int8 param, Void return
TEST_F(TranspilerTest, GenerateFuncDeclInt8Param) {

    MapperFile input_file = m_ctx.source().addSource("test.src", "func(arg:Int8):Void := { };", true);
    MapperRange range(m_ctx.source().makeLoc(input_file, 1), m_ctx.source().makeLoc(input_file, 5));

    auto funcTerm = Term::Create(TermID::NAME, "func", range, parser::token_type::NAME);
    auto func = std::make_shared<FuncDecl>(std::move(funcTerm));
    func->m_params = std::vector<AstNodePtr>{};
    MapperRange param_range(m_ctx.source().makeLoc(input_file, 6), m_ctx.source().makeLoc(input_file, 9));
    auto paramTerm = Term::Create(TermID::NAME, "arg", param_range, parser::token_type::NAME);
    auto param = std::make_shared<Parameter>(std::move(paramTerm), std::make_shared<IdentType>("Int8"));
    func->m_params->push_back(param);
    func->m_type = std::make_shared<IdentType>("None");
    func->m_definition = Definition::fromBody({});

    std::vector<AstNodePtr> seq;
    seq.push_back(std::move(func));

    {
        SemanticPassRunner runner(m_ctx, *m_types);
        test::runTestSemantic(runner, seq, "\\unit-codegen-stmt"); // register function name, result ignored for codegen test
    }

    MapperFile out_idx = m_ctx.source().addOutput("test_func.cpp", true);
    ASSERT_FALSE(out_idx.isInvalid());

    CppTranspiler gen(codegenServices(m_ctx));
    gen.generateToFile(hirOf(seq), out_idx);

    std::string result = m_ctx.source().outputResult(out_idx);
    EXPECT_TRUE(result.find("void func(int8_t arg)") != std::string::npos) << "result: " << result;
    EXPECT_TRUE(result.find("{\n}") != std::string::npos) << "result: " << result;

    auto* reader = m_ctx.source().toReader();
    ASSERT_NE(reader, nullptr);
}

/// Test: function declaration with multiple params and return type
TEST_F(TranspilerTest, GenerateFuncDeclTyped) {

    MapperFile input_file = m_ctx.source().addSource("test.src", "func(a:Int32, b:Byte):Int64 := { ++ 0.0. ++; };", true);
    MapperRange range(m_ctx.source().makeLoc(input_file, 1), m_ctx.source().makeLoc(input_file, 5));
    MapperRange ret_range(m_ctx.source().makeLoc(input_file, 30), m_ctx.source().makeLoc(input_file, 45));

    auto funcTerm = Term::Create(TermID::NAME, "func", range, parser::token_type::NAME);
    auto func = std::make_shared<FuncDecl>(std::move(funcTerm));
    func->m_params = std::vector<AstNodePtr>{};
    MapperRange p1_range(m_ctx.source().makeLoc(input_file, 7), m_ctx.source().makeLoc(input_file, 8));
    auto p1Term = Term::Create(TermID::NAME, "a", p1_range, parser::token_type::NAME);
    auto p1 = std::make_shared<Parameter>(std::move(p1Term), std::make_shared<IdentType>("Int32"));
    func->m_params->push_back(p1);
    MapperRange p2_range(m_ctx.source().makeLoc(input_file, 7), m_ctx.source().makeLoc(input_file, 8));
    auto p2Term = Term::Create(TermID::NAME, "b", p2_range, parser::token_type::NAME);
    auto p2 = std::make_shared<Parameter>(std::move(p2Term), std::make_shared<IdentType>("Byte"));
    func->m_params->push_back(p2);
    func->m_type = std::make_shared<IdentType>("Int64");

    auto retTerm = Term::Create(TermID::NAME, "++", ret_range, parser::token_type::END);
    auto ret = std::make_shared<JumpStmt>(ParserToken::Kind::ReturnStmt, std::move(retTerm));
    auto val_ptr = std::make_shared<Literal>(ParserToken::Kind::IntLiteral, "0");
    ret->m_value = std::move(val_ptr);
    // Именованный return (func ++ 0 ++) - обычный return; неименованный `++ 0 ++` - исход.
    ret->m_label = std::make_shared<IdentName>("func");
    func->m_definition = Definition::fromBody({});
    (*func->body()).push_back(ret);

    std::vector<AstNodePtr> seq;
    seq.push_back(std::move(func));

    {
        SemanticPassRunner runner(m_ctx, *m_types);
        test::runTestSemantic(runner, seq, "\\unit-codegen-stmt"); // register function name, result ignored for codegen test
    }

    MapperFile out_idx = m_ctx.source().addOutput("test_func2.cpp", true);
    ASSERT_FALSE(out_idx.isInvalid());

    CppTranspiler gen(codegenServices(m_ctx));
    gen.generateToFile(hirOf(seq), out_idx);

    std::string result = m_ctx.source().outputResult(out_idx);
    // Возврат - зарегистрированный тип Int64 → каноническое C++-имя int64_t.
    EXPECT_TRUE(result.find("int64_t func(int32_t a, uint8_t b)") != std::string::npos) << "result: " << result;
    EXPECT_TRUE(result.find("return 0;") != std::string::npos) << "result: " << result;

    auto* reader = m_ctx.source().toReader();
    ASSERT_NE(reader, nullptr);
}

/// Test: forward function declaration (no body)
TEST_F(TranspilerTest, GenerateFuncDeclForward) {

    MapperFile input_file = m_ctx.source().addSource("test.src", "forward_func():Void := ;", true);
    MapperRange range(m_ctx.source().makeLoc(input_file, 1), m_ctx.source().makeLoc(input_file, 13));

    auto funcTerm = Term::Create(TermID::NAME, "forward_func", range, parser::token_type::NAME);
    auto func = std::make_shared<FuncDecl>(std::move(funcTerm));
    func->m_type = std::make_shared<IdentType>("Void");
    // no m_body = forward decl

    std::vector<AstNodePtr> seq;
    seq.push_back(std::move(func));

    {
        SemanticPassRunner runner(m_ctx, *m_types);
        test::runTestSemantic(runner, seq, "\\unit-codegen-stmt"); // register function name, result ignored for codegen test
    }

    MapperFile out_idx = m_ctx.source().addOutput("test_forward.cpp", true);
    ASSERT_FALSE(out_idx.isInvalid());

    CppTranspiler gen(codegenServices(m_ctx));
    gen.generateToFile(hirOf(seq), out_idx);

    std::string result = m_ctx.source().outputResult(out_idx);
    EXPECT_TRUE(result.find("void forward_func()") != std::string::npos) << "result: " << result;
    EXPECT_TRUE(result.find(";\n") != std::string::npos) << "result: " << result;

    auto* reader = m_ctx.source().toReader();
    ASSERT_NE(reader, nullptr);
}

/// Test: forward function declaration with Int32 return and params → декларация + #include <cstdint>
TEST_F(TranspilerTest, GenerateForwardFuncDeclInt32) {
    MapperFile input_file = m_ctx.source().addSource("test.src", "add(a:Int32, b:Int32):Int32 := ...;", true);
    MapperRange range(m_ctx.source().makeLoc(input_file, 1), m_ctx.source().makeLoc(input_file, 5));

    auto funcTerm = Term::Create(TermID::NAME, "add", range, parser::token_type::NAME);
    auto func = std::make_shared<FuncDecl>(std::move(funcTerm));
    func->m_params = std::vector<AstNodePtr>{};
    MapperRange p1(m_ctx.source().makeLoc(input_file, 7), m_ctx.source().makeLoc(input_file, 8));
    func->m_params->push_back(
        std::make_shared<Parameter>(std::move(Term::Create(TermID::NAME, "a", p1, parser::token_type::NAME)), std::make_shared<IdentType>("Int32")));
    MapperRange p2(m_ctx.source().makeLoc(input_file, 10), m_ctx.source().makeLoc(input_file, 11));
    func->m_params->push_back(
        std::make_shared<Parameter>(std::move(Term::Create(TermID::NAME, "b", p2, parser::token_type::NAME)), std::make_shared<IdentType>("Int32")));
    func->m_type = std::make_shared<IdentType>("Int32");
    // no m_body = forward decl

    std::vector<AstNodePtr> seq;
    seq.push_back(std::move(func));

    {
        SemanticPassRunner runner(m_ctx, *m_types);
        ASSERT_TRUE(test::runTestSemantic(runner, seq, "\\unit-codegen-stmt"));
    }

    MapperFile out_idx = m_ctx.source().addOutput("test_forward_int32.cpp", true);
    ASSERT_FALSE(out_idx.isInvalid());

    CppTranspiler gen(codegenServices(m_ctx));
    gen.generateToFile(hirOf(seq), out_idx);

    std::string result = m_ctx.source().outputResult(out_idx);
    EXPECT_TRUE(result.find("int32_t add(int32_t a, int32_t b);") != std::string::npos) << "result: " << result;
    EXPECT_TRUE(result.find("#include <cstdint>") != std::string::npos) << "result: " << result;

    auto* reader = m_ctx.source().toReader();
    ASSERT_NE(reader, nullptr);
}

/// Test: forward variable declaration (x:Int32 := ...; → extern int32_t x;)
TEST_F(TranspilerTest, GenerateForwardVarDecl) {
    MapperFile input_file = m_ctx.source().addSource("test.src", "x:Int32 := ...;", true);
    MapperRange range(m_ctx.source().makeLoc(input_file, 1), m_ctx.source().makeLoc(input_file, 2));

    auto nameTerm = Term::Create(TermID::NAME, "x", range, parser::token_type::NAME);
    auto var = std::make_shared<VarDecl>(std::move(nameTerm), std::make_shared<IdentType>("Int32"), nullptr);
    std::vector<AstNodePtr> seq;
    seq.push_back(std::move(var));

    {
        SemanticPassRunner runner(m_ctx, *m_types);
        ASSERT_TRUE(test::runTestSemantic(runner, seq, "\\unit-codegen-stmt"));
    }

    MapperFile out_idx = m_ctx.source().addOutput("test_fwdvar.cpp", true);
    ASSERT_FALSE(out_idx.isInvalid());

    CppTranspiler gen(codegenServices(m_ctx));
    gen.generateToFile(hirOf(seq), out_idx);

    std::string result = m_ctx.source().outputResult(out_idx);
    EXPECT_TRUE(result.find("extern int32_t x;") != std::string::npos) << "result: " << result;

    auto* reader = m_ctx.source().toReader();
    ASSERT_NE(reader, nullptr);
}

/// Test: throw statement (%| expr |% → throw expr;)
TEST_F(TranspilerTest, GenerateThrowStmt) {
    MapperFile input_file = m_ctx.source().addSource("test.src", "%| value |%;", true);
    MapperRange range(m_ctx.source().makeLoc(input_file, 1), m_ctx.source().makeLoc(input_file, 14));

    auto opTerm = Term::Create(TermID::TRANSFER, "%|", range, parser::token_type::END);
    auto stmt = std::make_shared<JumpStmt>(ParserToken::Kind::ThrowStmt, std::move(opTerm));
    stmt->m_value = std::make_shared<IdentName>("value");
    std::vector<AstNodePtr> seq;
    seq.push_back(std::move(stmt));

    {
        SemanticPassRunner runner(m_ctx, *m_types);
        test::runTestSemantic(runner, seq, "\\unit-codegen-stmt");
    }

    MapperFile out_idx = m_ctx.source().addOutput("test_throw.cpp", true);
    ASSERT_FALSE(out_idx.isInvalid());

    CppTranspiler gen(codegenServices(m_ctx));
    gen.generateToFile(hirOf(seq), out_idx);

    std::string result = m_ctx.source().outputResult(out_idx);
    EXPECT_TRUE(result.find("throw value;") != std::string::npos) << "result: " << result;
}

/// Test: empty unnamed transfer (%| _ |%) is rejected — no throw is emitted.
TEST_F(TranspilerTest, GenerateThrowEmptyRejected) {
    MapperFile input_file = m_ctx.source().addSource("test.src", "%| _ |%;", true);
    MapperRange range(m_ctx.source().makeLoc(input_file, 1), m_ctx.source().makeLoc(input_file, 7));

    auto opTerm = Term::Create(TermID::TRANSFER, "%|", range, parser::token_type::END);
    auto stmt = std::make_shared<JumpStmt>(ParserToken::Kind::ThrowStmt, std::move(opTerm));
    std::vector<AstNodePtr> seq;
    seq.push_back(std::move(stmt));

    {
        SemanticPassRunner runner(m_ctx, *m_types);
        test::runTestSemantic(runner, seq, "\\unit-codegen-stmt");
    }

    MapperFile out_idx = m_ctx.source().addOutput("test_throw_empty.cpp", true);
    ASSERT_FALSE(out_idx.isInvalid());

    CppTranspiler gen(codegenServices(m_ctx));
    // Контракт: пустое возбуждение — ошибка анализатора; в кодогене это ICE ([diag.layer-matches-check]/[ice.only-unreachable]).
    EXPECT_THROW(gen.generateToFile(hirOf(seq), out_idx), ice::InternalCompilerError);

    std::string result = m_ctx.source().outputResult(out_idx);
    EXPECT_TRUE(result.find("throw") == std::string::npos) << "result: " << result;
}

/// Test: try/catch-блок (`{| ... |}` → `try{...}catch(type&){}`).
TEST_F(TranspilerTest, GenerateTryCatchStmt) {
    MapperFile input_file = m_ctx.source().addSource("test.src", "{| %| err |%; |};", true);
    MapperRange range(m_ctx.source().makeLoc(input_file, 1), m_ctx.source().makeLoc(input_file, 15));

    auto blockTerm = Term::Create(TermID::BLOCK_TRY, "{|", MapperRange(m_ctx.source().makeLoc(input_file, 1), m_ctx.source().makeLoc(input_file, 16)),
                                  parser::token_type::END);
    auto block = std::make_shared<TryCatchStmt>(ParserToken::Kind::TryCatchStmt, std::move(blockTerm));
    auto throwTerm = Term::Create(TermID::TRANSFER, "%|", MapperRange(m_ctx.source().makeLoc(input_file, 5), m_ctx.source().makeLoc(input_file, 13)),
                                  parser::token_type::END);
    auto throwStmt = std::make_shared<JumpStmt>(ParserToken::Kind::ThrowStmt, std::move(throwTerm));
    throwStmt->m_value = std::make_shared<IdentName>("err");
    block->m_body.push_back(std::move(throwStmt));
    // синтетическая ветка catch по базовому типу исключения `Exception`
    auto cb = std::make_shared<CatchBlock>(ParserToken::Kind::CatchBlock);
    cb->m_binding = std::make_shared<IdentType>(std::string("std::exception"));
    block->m_catches.push_back(std::move(cb));
    std::vector<AstNodePtr> seq;
    seq.push_back(std::move(block));

    {
        SemanticPassRunner runner(m_ctx, *m_types);
        test::runTestSemantic(runner, seq, "\\unit-codegen-stmt");
    }

    MapperFile out_idx = m_ctx.source().addOutput("test_trycatch.cpp", true);
    ASSERT_FALSE(out_idx.isInvalid());

    CppTranspiler gen(codegenServices(m_ctx));
    gen.generateToFile(hirOf(seq), out_idx);

    std::string result = m_ctx.source().outputResult(out_idx);
    EXPECT_TRUE(result.find("try {") != std::string::npos) << "result: " << result;
    EXPECT_TRUE(result.find("catch (std::exception&)") != std::string::npos) << "result: " << result;
    EXPECT_TRUE(result.find("throw err;") != std::string::npos) << "result: " << result;
    EXPECT_TRUE(result.find("#include <exception>") != std::string::npos) << "result: " << result;
}

/// Test: standalone literal in sequence (42 → 42;)
TEST_F(TranspilerTest, GenerateStandaloneLiteral) {
    MapperFile input_file = m_ctx.source().addSource("test.src", "42;", true);
    MapperRange range(m_ctx.source().makeLoc(input_file, 1), m_ctx.source().makeLoc(input_file, 4));

    auto litTerm = Term::Create(TermID::INTEGER, "42", range, parser::token_type::END);
    std::vector<AstNodePtr> seq;
    seq.push_back(std::make_shared<Literal>(ParserToken::Kind::IntLiteral, std::move(litTerm)));

    {
        SemanticPassRunner runner(m_ctx, *m_types);
        test::runTestSemantic(runner, seq, "\\unit-codegen-stmt");
    }

    MapperFile out_idx = m_ctx.source().addOutput("test_literal.cpp", true);
    ASSERT_FALSE(out_idx.isInvalid());

    CppTranspiler gen(codegenServices(m_ctx));
    gen.generateToFile(hirOf(seq), out_idx);

    std::string result = m_ctx.source().outputResult(out_idx);
    EXPECT_TRUE(result.find("42;") != std::string::npos) << "result: " << result;
}

/// Test: standalone narrow string literal ("hello" → "hello";)
TEST_F(TranspilerTest, GenerateStandaloneStringLiteral) {
    MapperFile input_file = m_ctx.source().addSource("test.src", "\"hello\";", true);
    MapperRange range(m_ctx.source().makeLoc(input_file, 1), m_ctx.source().makeLoc(input_file, 9));

    auto litTerm = Term::Create(TermID::STRCHAR, "hello", range, parser::token_type::END);
    std::vector<AstNodePtr> seq;
    seq.push_back(std::make_shared<Literal>(ParserToken::Kind::StrChar, std::move(litTerm)));

    {
        SemanticPassRunner runner(m_ctx, *m_types);
        test::runTestSemantic(runner, seq, "\\unit-codegen-stmt");
    }

    MapperFile out_idx = m_ctx.source().addOutput("test_str_literal.cpp", true);
    ASSERT_FALSE(out_idx.isInvalid());

    CppTranspiler gen(codegenServices(m_ctx));
    gen.generateToFile(hirOf(seq), out_idx);

    std::string result = m_ctx.source().outputResult(out_idx);
    EXPECT_TRUE(result.find("\"hello\";") != std::string::npos) << "result: " << result;
}

/// Test: Sequence node walks body (nested declarations)
TEST_F(TranspilerTest, UnproducibleKindIsExplicitError) {
    // Program не производится AST-конвертером: попадание в кодоген - нарушение инварианта,
    // а не молчаливый skip.
    MapperFile input_file = m_ctx.source().addSource("program.src", "program", true);
    MapperRange range(m_ctx.source().makeLoc(input_file, 1), m_ctx.source().makeLoc(input_file, 8));
    auto term = Term::Create(TermID::NAME, "program", range, parser::token_type::NAME);
    std::vector<AstNodePtr> seq;
    seq.push_back(std::make_shared<AstNodeAttr>(ParserToken::Kind::Program, std::move(term)));

    MapperFile out_idx = m_ctx.source().addOutput("program_out.cpp", true);
    CppTranspiler gen(codegenServices(m_ctx));
    EXPECT_THROW(gen.generateToFile(hirOf(seq), out_idx), std::exception);
}

TEST_F(TranspilerTest, GenerateSequenceWalk) {
    MapperFile input_file = m_ctx.source().addSource("test.src", "{ x := 1; y := 2; }", true);
    MapperRange range(m_ctx.source().makeLoc(input_file, 1), m_ctx.source().makeLoc(input_file, 22));

    MapperRange range_x(m_ctx.source().makeLoc(input_file, 3), m_ctx.source().makeLoc(input_file, 10));
    MapperRange range_y(m_ctx.source().makeLoc(input_file, 12), m_ctx.source().makeLoc(input_file, 19));

    auto seqTerm = Term::Create(TermID::SEQUENCE, "", range, parser::token_type::END);
    auto seq_node = std::make_shared<Sequence>(ParserToken::Kind::sequence, std::move(seqTerm));

    std::string xName = "x";
    auto xTerm = Term::Create(TermID::NAME, xName, range_x, parser::token_type::NAME);
    seq_node->m_body.push_back(std::make_shared<VarDecl>(std::move(xTerm), nullptr, std::make_shared<Literal>(ParserToken::Kind::IntLiteral, "1")));

    std::string yName = "y";
    auto yTerm = Term::Create(TermID::NAME, yName, range_y, parser::token_type::NAME);
    seq_node->m_body.push_back(std::make_shared<VarDecl>(std::move(yTerm), nullptr, std::make_shared<Literal>(ParserToken::Kind::IntLiteral, "2")));

    std::vector<AstNodePtr> seq;
    seq.push_back(std::move(seq_node));

    {
        SemanticPassRunner runner(m_ctx, *m_types);
        test::runTestSemantic(runner, seq, "\\unit-codegen-stmt");
    }

    MapperFile out_idx = m_ctx.source().addOutput("test_seq.cpp", true);
    ASSERT_FALSE(out_idx.isInvalid());

    CppTranspiler gen(codegenServices(m_ctx));
    gen.generateToFile(hirOf(seq), out_idx);

    std::string result = m_ctx.source().outputResult(out_idx);
    EXPECT_TRUE(result.find("int8_t x = 1;") != std::string::npos) << "result: " << result;
    EXPECT_TRUE(result.find("int8_t y = 2;") != std::string::npos) << "result: " << result;
}

/// Test: narrow string literal with embedded quote is escaped ("a\"b" → "a\"b")
TEST_F(TranspilerTest, GenerateStringWithEscapedQuote) {
    MapperFile input_file = m_ctx.source().addSource("test.src", "s := \"a\\\"b\";", true);
    MapperRange range(m_ctx.source().makeLoc(input_file, 1), m_ctx.source().makeLoc(input_file, 7));

    std::string name = "s";
    auto term = Term::Create(TermID::NAME, name, range, parser::token_type::NAME);
    auto var = std::make_shared<VarDecl>(std::move(term), nullptr, std::make_shared<Literal>(ParserToken::Kind::StrChar, "a\\\"b"));
    std::vector<AstNodePtr> seq;
    seq.push_back(std::move(var));

    {
        SemanticPassRunner runner(m_ctx, *m_types);
        test::runTestSemantic(runner, seq, "\\unit-codegen-stmt");
    }

    MapperFile out_idx = m_ctx.source().addOutput("test_esc.cpp", true);
    ASSERT_FALSE(out_idx.isInvalid());

    CppTranspiler gen(codegenServices(m_ctx));
    gen.generateToFile(hirOf(seq), out_idx);

    std::string result = m_ctx.source().outputResult(out_idx);
    EXPECT_TRUE(result.find("std::basic_string<char, std::char_traits<char>, std::allocator<char>> s = \"a\\\"b\";") != std::string::npos)
        << "result: " << result;
}

/// Test: атрибут иммутабельности (attr::Const) не меняет генерируемый код (current behaviour).
TEST_F(TranspilerTest, GenerateConstAttrUnchanged) {
    MapperFile input_file = m_ctx.source().addSource("test.src", "x := 42;", true);
    MapperRange range(m_ctx.source().makeLoc(input_file, 1), m_ctx.source().makeLoc(input_file, 13));

    std::string name = "x";
    auto term = Term::Create(TermID::NAME, name, range, parser::token_type::NAME);
    auto var = std::make_shared<VarDecl>(std::move(term), nullptr, std::make_shared<Literal>(ParserToken::Kind::IntLiteral, "42"));
    var->addAttr(m_ctx.attrs().lookup(attr::Const).value()); // иммутабельная переменная (атрибут)
    std::vector<AstNodePtr> seq;
    seq.push_back(std::move(var));

    {
        SemanticPassRunner runner(m_ctx, *m_types);
        test::runTestSemantic(runner, seq, "\\unit-codegen-stmt");
    }

    MapperFile out_idx = m_ctx.source().addOutput("test_mut.cpp", true);
    ASSERT_FALSE(out_idx.isInvalid());

    CppTranspiler gen(codegenServices(m_ctx));
    gen.generateToFile(hirOf(seq), out_idx);

    std::string result = m_ctx.source().outputResult(out_idx);
    EXPECT_TRUE(result.find("const int8_t x = 42;") != std::string::npos) << "result: " << result;
}

/// Test: `x := :Int32` невалидно - в `:=` справа должно быть значение, а не тип-имя
/// (тип объявляется через `::=`). Семантика выдаёт явную ошибку.
TEST_F(TranspilerTest, GenerateTypeNameExprIsError) {
    MapperFile input_file = m_ctx.source().addSource("test.src", "x := :Int32;", true);
    MapperRange range(m_ctx.source().makeLoc(input_file, 1), m_ctx.source().makeLoc(input_file, 13));

    std::string name = "x";
    auto term = Term::Create(TermID::NAME, name, range, parser::token_type::NAME);
    auto var = std::make_shared<VarDecl>(std::move(term), nullptr, std::make_shared<IdentType>("Int32"));
    std::vector<AstNodePtr> seq;
    seq.push_back(std::move(var));

    SemanticPassRunner runner(m_ctx, *m_types);
    EXPECT_FALSE(test::runTestSemantic(runner, seq, "\\unit-codegen-stmt"));
    EXPECT_GT(m_ctx.diag().errorCount(), 0);
}

/// Test: нетипизированная переменная с инициализатором, у которой тип не выведен (семантика не
/// запускалась → inferredType INVALID) и таблица символов недоступна → ЯВНАЯ диагностика, а НЕ
/// тихий fallback на std::any (AGENTS rule 5 / без fallback).
TEST_F(TranspilerTest, GenerateUntypedVarUnknownTypeIsErrorNoFallback) {
    MapperFile input_file = m_ctx.source().addSource("test.src", "x := 42;", true);
    MapperRange range(m_ctx.source().makeLoc(input_file, 1), m_ctx.source().makeLoc(input_file, 8));

    auto term = Term::Create(TermID::NAME, "x", range, parser::token_type::NAME);
    auto var = std::make_shared<VarDecl>(std::move(term), nullptr, std::make_shared<Literal>(ParserToken::Kind::IntLiteral, "42"));
    std::vector<AstNodePtr> seq;
    seq.push_back(std::move(var));

    MapperFile out_idx = m_ctx.source().addOutput("test_err.cpp", true);
    ASSERT_FALSE(out_idx.isInvalid());
    CppTranspiler gen(codegenServices(m_ctx)); // без разрешённой таблицы символов
    // Невыведенный тип — нарушение контракта анализатора: кодоген не валидирует, а падает ICE.
    EXPECT_THROW(gen.generateToFile(hirOf(seq), out_idx), ice::InternalCompilerError);

    std::string result = m_ctx.source().outputResult(out_idx);
    EXPECT_EQ(result.find("std::any"), std::string::npos) << "no silent std::any fallback: " << result;
}

/// Test: addNameMapping for variable name is queryable via outNameOf.

} // namespace trust
