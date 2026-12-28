#include "syntax/parser_test_fixture.hpp"
#include "location/module_name.hpp"

using namespace trust;
TEST_F(ParserTest, Docs) {
    ASSERT_TRUE(Parse("/** doc */ { }"));
    ASSERT_TRUE(Parse("## \n{ }"));
    ASSERT_TRUE(Parse("{ ## doc\n }"));

    ASSERT_TRUE(Parse("/** doc\n\n */\n value := { };"));
    ASSERT_TRUE(Parse("## doc1 \n## doc2\n value := { };"));
    ASSERT_TRUE(Parse("value := 100; ##< doc"));
    ASSERT_TRUE(Parse("value := 100; ##< doc\n"));
}

TEST_F(ParserTest, HelloWorld) {
    ASSERT_TRUE(Parse("hello(str=\"\") := { printf(format:FmtChar, ...):Int32 := Pointer(\"printf\"); printf(\"%s\", $1); $str;};"));
    //    ASSERT_EQ("!!!!!!!!!!!!!!", ast->toString());
}

TEST_F(ParserTest, EnumTypeDecl) {
    // Enum через :Enum(...) / (...):Enum (как Tuple) - DictLiteral с аннотацией Enum.
    EXPECT_TRUE(Parse("Color ::= :Enum(RED, GREEN);"));
    EXPECT_TRUE(Parse("Color ::= (RED, GREEN,):Enum;"));
    EXPECT_TRUE(Parse("Color ::= :Enum(RED=1, GREEN=2);"));
    EXPECT_TRUE(Parse("Color ::= (RED=1, GREEN=2,):Enum;"));
    EXPECT_TRUE(Parse("Color ::= :Enum(RED:Int64=0, GREEN);"));
    EXPECT_TRUE(Parse("Color ::= (RED:Int64=0, GREEN,):Enum;"));
}

TEST_F(ParserTest, NativeClassForwardDecl) {
    // Forward-объявление нативного класса / шаблон-класса через `::=`.
    EXPECT_TRUE(Parse("@include(\"string\") String ::= %std::string { };"));
    EXPECT_TRUE(Parse("String ::= %std::string { size(): UInt64 := ...; @::st(): Void := ...; };"));
    // Явная реализация шаблон-класса `<T1,T2> Pair ::= %std::pair<T1,T2> { ... };`.
    EXPECT_TRUE(Parse("@include(\"utility\") <T1,T2> Pair ::= %std::pair<T1,T2> { first(): T1 := ...; };"));
    // Обобщённая форма (сахар) парсится; диагностика «not implemented» - в семантике.
    EXPECT_TRUE(Parse("<T1,T2> Pair ::= <T1,T2> %std::pair { };"));
    // RHS - ЛЮБОЕ имя (native - с ведущим '%'; обычное имя тоже допустимо).
    EXPECT_TRUE(Parse("Cls ::= std::shared_ptr { };"));
}

TEST_F(ParserTest, Closure) {
    EXPECT_TRUE(Parse("closure() ::= [](){};"));
    EXPECT_TRUE(Parse("closure() ::= [...](){};"));
    EXPECT_TRUE(Parse("closure() ::= [name](){};"));
    EXPECT_TRUE(Parse("closure() ::= [*name, &name](){};"));

    EXPECT_TRUE(Parse("closure() ::= [](): Int32 {};"));
    EXPECT_TRUE(Parse("closure() ::= [...](): Int32 {};"));
    EXPECT_TRUE(Parse("closure() ::= [... :Int32](): Int32 {};"));
    EXPECT_TRUE(Parse("closure() ::= [name](): Int32 {};"));
    EXPECT_TRUE(Parse("closure() ::= [*name, &name](): Int32 {};"));

    EXPECT_TRUE(Parse("closure(): Int32 ::= [](arg){};"));
    EXPECT_TRUE(Parse("closure(): Int32 ::= [...](arg:Int32, arg2){};"));
    EXPECT_TRUE(Parse("closure(): Int32 ::= [name](arg, arg2=0){};"));
    EXPECT_TRUE(Parse("closure(): Int32 ::= [*name, &name](arg, arg2:Int32=0){};"));

    EXPECT_TRUE(Parse("closure(): Int32 ::= [](arg^):Int32 {};"));
    EXPECT_TRUE(Parse("closure(): Int32 ::= [...](arg^:Int32, arg2^):Int32 {};"));
    EXPECT_TRUE(Parse("closure(): Int32 ::= [... :Int32](arg^:Int32, arg2^):Int32 {};"));
    EXPECT_TRUE(Parse("closure(): Int32 ::= [name](arg, arg2=0) :Int32 {};"));
    EXPECT_TRUE(Parse("closure(): Int32 ::= [*name, &name](arg, arg2:Int32=0) :Int32 {};"));
}

TEST_F(ParserTest, Class) {
    // Определение класса через `::=`: базы БЕЗ скобок (типы-ссылки), допускается перечисление
    // для множественного наследования и шаблонные базы `:Class<:T>`. Тело - поля/методы через `:=`.
    EXPECT_TRUE(Parse(":Name ::= :Class{ x := 1; };"));
    EXPECT_EQ(0, m_ctx.diag().errorCount()) << "simple class def";
    EXPECT_TRUE(Parse(":Name ::= :Class1, :Class<:T>{ x := 1; };"));
    EXPECT_EQ(0, m_ctx.diag().errorCount()) << "multi-inheritance with template base";
    EXPECT_TRUE(Parse(":Name ::= :Class<:T>{ x := 1; };"));
    EXPECT_EQ(0, m_ctx.diag().errorCount()) << "template base";
    EXPECT_TRUE(Parse(":Name ::= :Class<:Int32>{ x := 1; };"));
    EXPECT_EQ(0, m_ctx.diag().errorCount()) << "template base with concrete arg";
    EXPECT_TRUE(Parse(":Name ::= :ns::Class{ x := 1; };"));
    EXPECT_EQ(0, m_ctx.diag().errorCount()) << "namespaced base";
    EXPECT_TRUE(Parse(":Name ::= :_{ filed1 = 1; };"));
    EXPECT_EQ(0, m_ctx.diag().errorCount()) << "anonymous base";

    // Методы/поля/конструктор/деструктор в теле класса - ТОЛЬКО через `:=`.
    EXPECT_TRUE(Parse(":Name ::= :Class{ m() := {}; x := 1; };"));
    EXPECT_EQ(0, m_ctx.diag().errorCount()) << "method + field";
    EXPECT_TRUE(Parse(":Name ::= :Class{ func1() := {}; func2() := {}; };"));
    EXPECT_EQ(0, m_ctx.diag().errorCount()) << "two methods via :=";
    EXPECT_TRUE(Parse(":Name ::= :Class{ Name() := Class1(), :Class<:T>(100){ }; };"));
    EXPECT_EQ(0, m_ctx.diag().errorCount()) << "constructor with base calls (incl. template)";
    EXPECT_TRUE(Parse(":Name ::= :Class{ ~Name() := { }; };"));
    EXPECT_EQ(0, m_ctx.diag().errorCount()) << "destructor";
    EXPECT_TRUE(Parse(":Name ::= :Class{ m() := {}; x := 1; ~Name() := { }; };"));
    EXPECT_EQ(0, m_ctx.diag().errorCount()) << "method + field + destructor";

    // Конструктор вне `::=` (метод с телом-классом через `:=`).
    EXPECT_TRUE(Parse("Name() := :Class(), Class(){};"));
    EXPECT_TRUE(Parse("::Name() := ::Func(){ func1() := {}; func2() := {};};"));

    // Негативные случаи (ошибки синтаксиса, Parse возвращает не-null, проверяем errorCount).
    Parse(":Name ::= :Class(){ x := 1; };");
    EXPECT_GT(m_ctx.diag().errorCount(), 0) << "bases must not have parentheses";
    Parse(":Point ::= { x := 0; };");
    EXPECT_GT(m_ctx.diag().errorCount(), 0) << "class must have at least one base";
    Parse(":Name ::= :Class{ x := 1 };");
    EXPECT_GT(m_ctx.diag().errorCount(), 0) << "class body must end with ';'";
    Parse(":Name ::= :Class{ func() ::= {}; };");
    EXPECT_GT(m_ctx.diag().errorCount(), 0) << "methods are created only via ':='";
}

TEST_F(ParserTest, Module) {
    ASSERT_TRUE(Parse("\\\\module(func)"));
    ASSERT_TRUE(Parse("\\\\dir\\mod_ule(func)"));
    ASSERT_TRUE(Parse("\\\\dir\\dir\\mod__ule(func)"));

    //    ASSERT_TRUE(Parse("\\module (*)"));
    //    ASSERT_TRUE(Parse("\\dir\\module (*)"));
    //    ASSERT_TRUE(Parse("\\\\dir\\dir\\module (*)"));
    //
    //    ASSERT_TRUE(Parse("\\\\module (func, func2)"));
    //    ASSERT_TRUE(Parse("\\dir\\module (func, *)"));
    //    ASSERT_TRUE(Parse("\\dir\\dir\\module (func, _)"));
    //
    //    ASSERT_TRUE(Parse("\\module (func, ::func2)"));
    //    ASSERT_TRUE(Parse("\\dir\\module (ns::func, *)"));
    //    ASSERT_TRUE(Parse("\\dir\\dir\\module (::ns::func, _)"));

    ASSERT_TRUE(Parse("\\\\module (name=func, name=func2, name=::func3)"));
    ASSERT_TRUE(Parse("\\\\dir\\module (name=ns::func, name=\"\")"));
    ASSERT_TRUE(Parse("\\\\dir\\dir\\module (name=::ns::func, name=_)"));

    ASSERT_TRUE(Parse("\\\\module::var"));
    ASSERT_TRUE(Parse("\\\\module::ns::var"));
    ASSERT_TRUE(Parse("\\\\module::ns::func()"));

    ASSERT_TRUE(Parse("\\\\dir\\module::var"));
    ASSERT_TRUE(Parse("\\\\dir\\dir\\module::ns::var"));
    ASSERT_TRUE(Parse("\\\\dir\\dir\\dir\\module::ns::func()"));

    //    ASSERT_TRUE(Parse("\\module (name=func, name=::name::*)"));
    //    ASSERT_TRUE(Parse("\\dir.module (name=ns::name::*, name=*)"));

    ASSERT_FALSE(isValidModuleLogicalName("\\_module"));
    ASSERT_FALSE(isValidModuleLogicalName("\\\\_module"));
    ASSERT_FALSE(isValidModuleLogicalName("\\\\module_"));
    ASSERT_FALSE(isValidModuleLogicalName("\\\\module_"));

    m_ctx.diag().clear();
    EXPECT_NO_THROW(Parse("\\_module"));
    EXPECT_EQ(m_ctx.diag().errorCount(), 0); // один ведущий бэкслеш — файл программы, не модуль
    m_ctx.diag().clear();
    EXPECT_NO_THROW(Parse("\\\\_module"));
    EXPECT_GT(m_ctx.diag().errorCount(), 0);
    m_ctx.diag().clear();
    EXPECT_NO_THROW(Parse("\\\\module_"));
    EXPECT_GT(m_ctx.diag().errorCount(), 0);
    m_ctx.diag().clear();
    EXPECT_NO_THROW(Parse("\\\\module_"));
    EXPECT_GT(m_ctx.diag().errorCount(), 0);
}

TEST_F(ParserTest, SkipBrackets) {

    Macro macro(m_ctx);
    SequenceType buffer;

    ASSERT_EQ(0, Parser::SkipBrackets(buffer, 0));
    ASSERT_EQ(0, Parser::SkipBrackets(buffer, 1));

    buffer.push_back(Term::Create(TermID::NAME, "name", {}, parser::token_type::NAME));

    ASSERT_EQ(0, Parser::SkipBrackets(buffer, 0));
    ASSERT_EQ(0, Parser::SkipBrackets(buffer, 1));

    buffer.push_back(Term::Create(TermID::LPAREN, "(", {}, parser::token_type::LPAREN));
    ASSERT_EQ(0, Parser::SkipBrackets(buffer, 0));
    ASSERT_ANY_THROW(Parser::SkipBrackets(buffer, 1));

    buffer.push_back(Term::Create(TermID::RPAREN, ")", {}, parser::token_type::RPAREN));
    ASSERT_EQ(0, Parser::SkipBrackets(buffer, 0));
    ASSERT_EQ(2, Parser::SkipBrackets(buffer, 1));
    ASSERT_EQ(0, Parser::SkipBrackets(buffer, 2));

    buffer.insert(buffer.begin(), Term::Create(TermID::NAME, "first", {}, parser::token_type::NAME)); // first name ( )

    ASSERT_EQ(0, Parser::SkipBrackets(buffer, 0));
    ASSERT_EQ(0, Parser::SkipBrackets(buffer, 1));

    ASSERT_EQ(0, Parser::SkipBrackets(buffer, 0));
    ASSERT_EQ(0, Parser::SkipBrackets(buffer, 1));
    ASSERT_EQ(2, Parser::SkipBrackets(buffer, 2));
    ASSERT_EQ(0, Parser::SkipBrackets(buffer, 3));

    buffer.insert(buffer.end() - 1, Term::Create(TermID::ELLIPSIS, "...", {}, parser::token_type::ELLIPSIS));
    ASSERT_EQ(0, Parser::SkipBrackets(buffer, 0));
    ASSERT_EQ(0, Parser::SkipBrackets(buffer, 1));
    ASSERT_EQ(3, Parser::SkipBrackets(buffer, 2));
    ASSERT_EQ(0, Parser::SkipBrackets(buffer, 3));
    ASSERT_EQ(0, Parser::SkipBrackets(buffer, 4));
    ASSERT_EQ(0, Parser::SkipBrackets(buffer, 5));

    buffer.insert(buffer.end() - 1, Term::Create(TermID::NAME, "name", {}, parser::token_type::NAME));
    ASSERT_EQ(0, Parser::SkipBrackets(buffer, 0));
    ASSERT_EQ(0, Parser::SkipBrackets(buffer, 1));
    ASSERT_EQ(4, Parser::SkipBrackets(buffer, 2));
    ASSERT_EQ(0, Parser::SkipBrackets(buffer, 3));
    ASSERT_EQ(0, Parser::SkipBrackets(buffer, 4));
    ASSERT_EQ(0, Parser::SkipBrackets(buffer, 5));
    ASSERT_EQ(0, Parser::SkipBrackets(buffer, 6));
}

TEST_F(ParserTest, MacroCreate) {
    MacroPtr macro = std::make_shared<Macro>(m_ctx);
    TermPtr term;
    ASSERT_NO_THROW(term = Parse("@@ name @@ macro @@@@;", macro));
    ASSERT_TRUE(term);
    ASSERT_TRUE(term->m_left) << term->toString();
    ASSERT_TRUE(term->m_right) << term->toString();

    // Повторное определение той же сигнатуры (в т.ч. внутри блока) - по умолчанию предупреждение.
    m_ctx.diag().clear();
    EXPECT_NO_THROW(Parse("{ @@ name @@ macro } @@@@;", macro));
}

TEST_F(ParserTest, Convert) {
    std::vector<const char*> list = {
        "brother(human!, human!)?;",
        "func(arg1, arg2 = 5) :- { ($arg1 < $2) -> {% return $arg1; %}, [...] --> {% return *$1 * *$2; %}; };",
        "func_sum(arg1, arg2) :- {$arg1 + $arg2;};",
    };
    Parser parser(m_ctx);
    for (size_t i = 0; i < list.size(); i++) {
        ASSERT_NO_THROW(parser.ParseText(list[i]);) << "FROM: " << list[i];
        std::string to_str = parser.GetAst()->toString() + ";";
        ASSERT_NO_THROW(parser.ParseText(to_str);) << "CONVERT: " << to_str;
    }
}

// ===== Покрытие аргументов функций в определениях и вызовах =====

TEST_F(ParserTest, FuncAssignOpsEq) {
    ASSERT_TRUE(Parse("func(arg) = { };"));
    ASSERT_EQ(TermID::ASSIGN, ast->getTermID()) << trust::toString(ast->getTermID());
    ASSERT_EQ("func(arg)={};", ast->toString());

    ASSERT_TRUE(Parse("func(arg1, arg2=2) = { };"));
    ASSERT_EQ(TermID::ASSIGN, ast->getTermID()) << trust::toString(ast->getTermID());
    ASSERT_EQ("func(arg1, arg2=2)={};", ast->toString());

    ASSERT_TRUE(Parse("func(arg:Int32=1) = { };"));
    ASSERT_EQ(TermID::ASSIGN, ast->getTermID()) << trust::toString(ast->getTermID());
    ASSERT_EQ("func(arg:Int32=1)={};", ast->toString());

    ASSERT_EQ(1, ast->m_left->size());
    ASSERT_EQ("arg", ast->m_left->at(0).first);
    ASSERT_EQ("1", ast->m_left->at(0).second->m_right->getText());
    // НОРМАЛИЗАЦИЯ: тип аргумента - единый слот m_type ARGUMENT-терма.
    ASSERT_TRUE(ast->m_left->at(0).second->m_type);
}

TEST_F(ParserTest, FuncAssignOpsCreateUse) {
    ASSERT_TRUE(Parse("func(arg) := { };"));
    ASSERT_EQ(TermID::CREATE_NAME, ast->getTermID()) << trust::toString(ast->getTermID());
    ASSERT_EQ("func(arg) := {};", ast->toString());

    ASSERT_TRUE(Parse("func(arg1:Int32=1, arg2) := { };"));
    ASSERT_EQ(TermID::CREATE_NAME, ast->getTermID()) << trust::toString(ast->getTermID());
    ASSERT_EQ("func(arg1:Int32=1, arg2) := {};", ast->toString());

    ASSERT_EQ(2, ast->m_left->size());
    ASSERT_EQ("arg1", ast->m_left->at(0).first);
    ASSERT_EQ("1", ast->m_left->at(0).second->m_right->getText());
    // НОРМАЛИЗАЦИЯ: тип аргумента - единый слот m_type ARGUMENT-терма.
    ASSERT_TRUE(ast->m_left->at(0).second->m_type);
    ASSERT_EQ("arg2", ast->m_left->at(1).second->getText());
}

TEST_F(ParserTest, FuncAssignOpsCreateNew) {
    // `::=` - ТОЛЬКО тип; `func(...) ::= { }` (функция с телом-блоком через ::=) - ОШИБКА
    // (функция определяется через `:=`).
    Parse("func(arg) ::= { };");
    ASSERT_GT(m_ctx.diag().errorCount(), 0);

    Parse("func(arg1, arg2=2) ::= { };");
    ASSERT_GT(m_ctx.diag().errorCount(), 0);

    Parse("func(arg:Int32=1, arg2) ::= { };");
    ASSERT_GT(m_ctx.diag().errorCount(), 0);
}

TEST_F(ParserTest, FuncAssignOpsAppend) {
    ASSERT_TRUE(Parse("func(arg) []= { };"));
    ASSERT_EQ(TermID::APPEND, ast->getTermID()) << trust::toString(ast->getTermID());
    ASSERT_EQ("func(arg) []= {};", ast->toString());

    ASSERT_TRUE(Parse("func(arg1:Int32=1, arg2) []= { };"));
    ASSERT_EQ(TermID::APPEND, ast->getTermID()) << trust::toString(ast->getTermID());
    ASSERT_EQ("func(arg1:Int32=1, arg2) []= {};", ast->toString());
}

TEST_F(ParserTest, CallArgTypePositional) {
    ASSERT_TRUE(Parse("term(arg:Int32);"));
    ASSERT_EQ(TermID::NAME, ast->getTermID()) << trust::toString(ast->getTermID());
    ASSERT_EQ("term", ast->getText());
    ASSERT_EQ(1, ast->size());
    ASSERT_EQ("arg:Int32", ast->at(0).second->toString());
    ASSERT_TRUE(ast->at(0).second->m_type);
    ASSERT_EQ(":Int32", ast->at(0).second->m_type->getText());

    ASSERT_TRUE(Parse("term(name:Int32=1);"));
    ASSERT_EQ(1, ast->size());
    ASSERT_EQ("name", ast->at(0).first);
    ASSERT_EQ("1", ast->at(0).second->m_right->getText());
    // НОРМАЛИЗАЦИЯ: тип аргумента - единый слот m_type ARGUMENT-терма.
    ASSERT_TRUE(ast->at(0).second->m_type);
    ASSERT_EQ(":Int32", ast->at(0).second->m_type->getText());
    ASSERT_EQ("term(name:Int32=1)", ast->toString());
}

TEST_F(ParserTest, CallArgTypeMixed) {
    ASSERT_TRUE(Parse("term(name=1, arg);"));
    ASSERT_EQ(TermID::NAME, ast->getTermID()) << trust::toString(ast->getTermID());
    ASSERT_EQ(2, ast->size());
    ASSERT_EQ("name", ast->at(0).first);
    ASSERT_EQ("1", ast->at(0).second->m_right->getText());
    ASSERT_EQ("arg", ast->at(1).second->getText());
    ASSERT_EQ("term(name=1, arg)", ast->toString());

    ASSERT_TRUE(Parse("term(arg:Int32, name=1);"));
    ASSERT_EQ(2, ast->size());
    ASSERT_EQ("arg", ast->at(0).second->getText());
    ASSERT_TRUE(ast->at(0).second->m_type);
    ASSERT_EQ(":Int32", ast->at(0).second->m_type->getText());
    ASSERT_EQ("name", ast->at(1).first);
    ASSERT_EQ("1", ast->at(1).second->m_right->getText());
    ASSERT_EQ("term(arg:Int32, name=1)", ast->toString());

    ASSERT_TRUE(Parse("term(name:Int32=1, arg2:Int64=2);"));
    ASSERT_EQ(2, ast->size());
    ASSERT_EQ("name", ast->at(0).first);
    ASSERT_EQ("1", ast->at(0).second->m_right->getText());
    // НОРМАЛИЗАЦИЯ: тип аргумента - единый слот m_type ARGUMENT-терма.
    ASSERT_TRUE(ast->at(0).second->m_type);
    ASSERT_EQ(":Int32", ast->at(0).second->m_type->getText());
    ASSERT_EQ("arg2", ast->at(1).first);
    ASSERT_EQ("2", ast->at(1).second->m_right->getText());
    // НОРМАЛИЗАЦИЯ: тип аргумента - единый слот m_type ARGUMENT-терма.
    ASSERT_TRUE(ast->at(1).second->m_type);
    ASSERT_EQ(":Int64", ast->at(1).second->m_type->getText());
    ASSERT_EQ("term(name:Int32=1, arg2:Int64=2)", ast->toString());
}

TEST_F(ParserTest, CallArgOps) {
    // ARGUMENT-обёртка: m_left=имя, m_right=значение
    ASSERT_TRUE(Parse("term(name=1+2);"));
    ASSERT_EQ(TermID::NAME, ast->getTermID()) << trust::toString(ast->getTermID());
    ASSERT_EQ(1, ast->size());
    ASSERT_EQ("name", ast->at(0).first);
    ASSERT_EQ(TermID::ARGUMENT, ast->at(0).second->getTermID());
    ASSERT_EQ("name", ast->at(0).second->m_left->getText());
    TermPtr op = ast->at(0).second->m_right;
    ASSERT_TRUE(op);
    ASSERT_EQ(TermID::OP_MATH, op->getTermID());
    ASSERT_EQ("+", op->getText());
    ASSERT_TRUE(op->m_left);
    ASSERT_TRUE(op->m_right);
    ASSERT_EQ("1", op->m_left->getText());
    ASSERT_EQ("2", op->m_right->getText());

    ASSERT_TRUE(Parse("term(name=(1+2)*3);"));
    ASSERT_EQ(1, ast->size());
    ASSERT_EQ("name", ast->at(0).first);
    op = ast->at(0).second->m_right;
    ASSERT_TRUE(op);
    ASSERT_EQ("*", op->getText());
    ASSERT_TRUE(op->m_left);
    ASSERT_TRUE(op->m_right);
    ASSERT_EQ("+", op->m_left->getText());

    ASSERT_TRUE(Parse("term(name=call(1+2));"));
    ASSERT_EQ(1, ast->size());
    ASSERT_EQ("name", ast->at(0).first);
    op = ast->at(0).second->m_right;
    ASSERT_TRUE(op);
    ASSERT_EQ("call", op->getText());
}

TEST_F(ParserTest, CallArgEllipsis) {
    ASSERT_TRUE(Parse("term(...arg);"));
    ASSERT_EQ(TermID::NAME, ast->getTermID()) << trust::toString(ast->getTermID());
    ASSERT_EQ(1, ast->size());
    ASSERT_EQ("term(...arg)", ast->toString());

    ASSERT_TRUE(Parse("term(... ...arg);"));
    ASSERT_EQ(TermID::NAME, ast->getTermID()) << trust::toString(ast->getTermID());
    ASSERT_EQ(1, ast->size());
    ASSERT_EQ("term(... ...arg)", ast->toString());

    ASSERT_TRUE(Parse("term(...arg...);"));
    ASSERT_EQ(TermID::NAME, ast->getTermID()) << trust::toString(ast->getTermID());
    ASSERT_EQ(1, ast->size());
    ASSERT_EQ("term(...arg...)", ast->toString());

    ASSERT_TRUE(Parse("term(name=1, ...args);"));
    ASSERT_EQ(2, ast->size());
    ASSERT_EQ("name", ast->at(0).first);
    ASSERT_EQ("1", ast->at(0).second->m_right->getText());
    ASSERT_EQ("term(name=1, ...args)", ast->toString());

    ASSERT_TRUE(Parse("term(...args, name=1);"));
    ASSERT_EQ(2, ast->size());
    ASSERT_EQ("name", ast->at(1).first);
    ASSERT_EQ("1", ast->at(1).second->m_right->getText());
    ASSERT_EQ("term(...args, name=1)", ast->toString());
}

TEST_F(ParserTest, CallArgRefType) {
    ASSERT_TRUE(Parse("term(&arg:Int32);"));
    ASSERT_EQ(TermID::NAME, ast->getTermID()) << trust::toString(ast->getTermID());
    ASSERT_EQ(1, ast->size());
    // Узел-оператор & оборачивает arg:Int32.
    ASSERT_EQ(TermID::OPERATOR_PTR, ast->at(0).second->getTermID()) << trust::toString(ast->at(0).second->getTermID());
    ASSERT_EQ("&", ast->at(0).second->getText());
    ASSERT_TRUE(ast->at(0).second->m_right);
    ASSERT_EQ("arg", ast->at(0).second->m_right->getText());
    ASSERT_TRUE(ast->at(0).second->m_right->m_type);
    ASSERT_EQ(":Int32", ast->at(0).second->m_right->m_type->getText());

    ASSERT_TRUE(Parse("term(&arg:Int32=val);"));
    ASSERT_EQ(1, ast->size());
    ASSERT_EQ("arg", ast->at(0).first);
    // ARGUMENT.m_right - узел-оператор &, его m_right - val; тип - единый слот m_type ARGUMENT-терма.
    ASSERT_EQ(TermID::OPERATOR_PTR, ast->at(0).second->m_right->getTermID()) << trust::toString(ast->at(0).second->m_right->getTermID());
    ASSERT_TRUE(ast->at(0).second->m_right->m_right);
    ASSERT_EQ("val", ast->at(0).second->m_right->m_right->getText());
    ASSERT_TRUE(ast->at(0).second->m_type);

    ASSERT_TRUE(Parse("term(*arg:Int32);"));
    ASSERT_EQ(1, ast->size());
    // take (*) - оператор; оборачивает arg:Int32.
    ASSERT_EQ(TermID::TAKE, ast->at(0).second->getTermID());
    ASSERT_EQ("*", ast->at(0).second->getText());
    ASSERT_TRUE(ast->at(0).second->m_right);
    ASSERT_EQ("arg", ast->at(0).second->m_right->getText());
    ASSERT_TRUE(ast->at(0).second->m_right->m_type);

    ASSERT_TRUE(Parse("term(&*arg:Int32=val);"));
    ASSERT_EQ(1, ast->size());
    ASSERT_EQ("arg", ast->at(0).first);
    // &* - узел-оператор OPERATOR_PTR (&*), оборачивает val; тип - единый слот m_type ARGUMENT-терма.
    ASSERT_EQ(TermID::OPERATOR_PTR, ast->at(0).second->m_right->getTermID()) << trust::toString(ast->at(0).second->m_right->getTermID());
    ASSERT_EQ("&*", ast->at(0).second->m_right->getText());
    ASSERT_TRUE(ast->at(0).second->m_right->m_right);
    ASSERT_EQ("val", ast->at(0).second->m_right->m_right->getText());
    ASSERT_TRUE(ast->at(0).second->m_type);
}

TEST_F(ParserTest, CallArgStringName) {
    ASSERT_TRUE(Parse("term(\"name\"=1);"));
    ASSERT_EQ(TermID::NAME, ast->getTermID()) << trust::toString(ast->getTermID());
    ASSERT_EQ(1, ast->size());
    ASSERT_EQ("name", ast->at(0).first);
    ASSERT_EQ("1", ast->at(0).second->m_right->getText());
    ASSERT_EQ("term(name=1)", ast->toString());
}

TEST_F(ParserTest, FuncFullCombinations) {
    ASSERT_TRUE(Parse("func(a:Int32=1, b, c:Int64=2, ...) := { };"));
    ASSERT_EQ(TermID::CREATE_NAME, ast->getTermID()) << trust::toString(ast->getTermID());
    ASSERT_EQ("func(a:Int32=1, b, c:Int64=2, ...) := {};", ast->toString());
    ASSERT_EQ(4, ast->m_left->size());

    // `::=` - ТОЛЬКО тип; функция с телом-блоком через `::=` - ОШИБКА (функция - через `:=`).
    Parse("func(a:Int32=val, b, c=2) ::= { };");
    ASSERT_GT(m_ctx.diag().errorCount(), 0);
}

// ===== Прямые тесты для FinalizeAndTest =====

TEST_F(ParserTest, FinalizeAndTestNoLeft) {
    // Вызов без m_left - только установка id
    auto term = Term::Create(TermID::NAME, "name", {}, parser::token_type::NAME);
    EXPECT_EQ(TermID::NAME, term->m_id);
    EXPECT_FALSE(term->m_left);

    term->FinalizeAndTest(TermID::STATIC);
    EXPECT_EQ(TermID::STATIC, term->m_id);
    EXPECT_EQ("name", term->getText());
    EXPECT_FALSE(term->m_left);
}

TEST_F(ParserTest, FinalizeAndTestNoLeftConst) {
    // Вызов без m_left с константным именем (заканчивается на ^)
    auto term = Term::Create(TermID::NAME, "const^", {}, parser::token_type::NAME);
    EXPECT_EQ("const^", term->getText());

    term->FinalizeAndTest(TermID::STATIC);
    EXPECT_EQ(TermID::STATIC, term->m_id);
    EXPECT_EQ("const^", term->getText()); // ^ сохраняется в имени
}

TEST_F(ParserTest, FinalizeAndTestTextJoin) {
    // Склейка текста из цепочки m_left
    // Создаём термы: name2 -> name1 -> term
    // где name2.m_left = name1, name1.m_left = term
    // После FinalizeAndTest m_text должен быть "termname1name2"
    // (insert(0, ...) - самый левый элемент оказывается в начале)
    auto name2 = Term::Create(TermID::NAME, "name2", {}, parser::token_type::NAME);
    auto name1 = Term::Create(TermID::NAME, "name1", {}, parser::token_type::NAME);
    auto term = Term::Create(TermID::NAME, "term", {}, parser::token_type::NAME);

    name2->m_left = name1;
    name1->m_left = term;

    EXPECT_TRUE(name2->m_left);
    EXPECT_EQ("name2", name2->getText());

    name2->FinalizeAndTest(TermID::STATIC);
    EXPECT_EQ(TermID::STATIC, name2->m_id);
    EXPECT_EQ("termname1name2", name2->getText());
    EXPECT_FALSE(name2->m_left); // m_left должен быть очищен
}

TEST_F(ParserTest, FinalizeAndTestTextJoinChain) {
    // Склейка текста из цепочки длиной 3: c -> b -> a
    // После FinalizeAndTest: m_text = "abc"
    auto c = Term::Create(TermID::NAME, "c", {}, parser::token_type::NAME);
    auto b = Term::Create(TermID::NAME, "b", {}, parser::token_type::NAME);
    auto a = Term::Create(TermID::NAME, "a", {}, parser::token_type::NAME);

    c->m_left = b;
    b->m_left = a;

    EXPECT_TRUE(c->m_left);
    EXPECT_EQ("c", c->getText());

    c->FinalizeAndTest(TermID::NATIVE);
    EXPECT_EQ(TermID::NATIVE, c->m_id);
    EXPECT_EQ("abc", c->getText());
    EXPECT_FALSE(c->m_left);

    // Проверяем, что m_left у b и a тоже сброшены
    EXPECT_FALSE(b->m_left);
    EXPECT_FALSE(a->m_left);
}

TEST_F(ParserTest, FinalizeAndTestWithNamespace) {
    // Моделируем ситуацию из grammar: ns_part ::= ns_part NAMESPACE NAME
    // Создаём цепочку: name2 -> NAMESPACE("::") -> name1
    // После FinalizeAndTest: m_text должен быть "name1::name2"
    // (insert(0, ...) - самый левый элемент в начале)
    auto name2 = Term::Create(TermID::NAME, "name2", {}, parser::token_type::NAME);
    auto ns = Term::Create(TermID::NAMESPACE, "::", {}, parser::token_type::NAMESPACE);
    auto name1 = Term::Create(TermID::NAME, "name1", {}, parser::token_type::NAME);

    name2->AppendLeft(ns);
    ns->AppendLeft(name1);

    EXPECT_TRUE(name2->m_left);
    EXPECT_EQ("name2", name2->getText());

    name2->FinalizeAndTest(TermID::STATIC);
    EXPECT_EQ(TermID::STATIC, name2->m_id);
    EXPECT_EQ("name1::name2", name2->getText());
    EXPECT_FALSE(name2->m_left);
}

// -- Конвертер Term→AstNode НЕ мутирует исходный Term (range-оверрайды вместо мутации). --
TEST_F(ParserTest, ConverterDoesNotMutateTerm) {
    MapperFile f = m_ctx.source().addSource("t.src", "x := 1;", true);
    MapperRange nameRange(m_ctx.source().makeLoc(f, 1), m_ctx.source().makeLoc(f, 2)); // "x"
    MapperRange opRange(m_ctx.source().makeLoc(f, 4), m_ctx.source().makeLoc(f, 4));   // ":="
    MapperRange litRange(m_ctx.source().makeLoc(f, 6), m_ctx.source().makeLoc(f, 7));  // "1"

    auto name = Term::Create(TermID::NAME, "x", nameRange, parser::token_type::END);
    auto lit = Term::Create(TermID::INTEGER, "1", litRange, parser::token_type::END);
    auto cn = Term::Create(TermID::CREATE_NAME, ":=", opRange, parser::token_type::END);
    cn->m_left = name;
    cn->m_right = lit;

    // Снапшоты range до конвертации.
    const auto nameBefore = name->m_mapperRange;
    const auto litBefore = lit->m_mapperRange;
    const auto cnBefore = cn->m_mapperRange;

    std::vector<AstNodePtr> nodes = TermToAstConverter::termToAst(cn, m_ctx);
    ASSERT_EQ(1, nodes.size());
    auto* vd = dynamic_cast<VarDecl*>(nodes[0].get());
    ASSERT_TRUE(vd);

    // Термы не мутированы: диапазоны имени и литерала остаются собственными.
    ASSERT_EQ(nameBefore.begin.offset(), name->m_mapperRange.begin.offset());
    ASSERT_EQ(nameBefore.end.offset(), name->m_mapperRange.end.offset());
    ASSERT_EQ(litBefore.begin.offset(), lit->m_mapperRange.begin.offset());
    ASSERT_EQ(litBefore.end.offset(), lit->m_mapperRange.end.offset());
    ASSERT_EQ(cnBefore.begin.offset(), cn->m_mapperRange.begin.offset());
    ASSERT_EQ(cnBefore.end.offset(), cn->m_mapperRange.end.offset());

    // Диапазон узла - расширенный [имя, expr], вычисляется на лету в VarDecl::range().
    ASSERT_EQ(nameRange.begin.offset(), vd->range().begin.offset()) << "VarDecl range begins at name";
    ASSERT_EQ(litRange.end.offset(), vd->range().end.offset()) << "VarDecl range ends at initializer";
}

// TermID без Kind (символьные терминалы) дают явную диагностику, а не тихий пустой узел.
// NAMESPACE — Kind=NotApplicable (маркер, в AST не попадает) и проверяется отдельно.
// AWAIT/YIELD РЕАЛИЗОВАНЫ (AwaitExpr/CoroutineYield), when_all/when_any — класс Sequence
// (kind WhenAll/WhenAny); проверяются отдельными тестами.
TEST_F(ParserTest, TermIdsWithoutKindReportError) {
    for (const TermID id : {TermID::LBRACE}) {
        m_ctx.diag().clear();
        auto term = Term::Create(id, "x");
        std::vector<AstNodePtr> nodes = TermToAstConverter::termToAst(term, m_ctx);
        ASSERT_GT(m_ctx.diag().errorCount(), 0) << "TermID " << toString(id) << " must report an error, not silently drop";
        ASSERT_TRUE(nodes.empty()) << "TermID " << toString(id) << " must not produce a node";
    }
}

// Named-аргумент name=value → CallArgument получает расширенный range [имя, значение].
TEST_F(ParserTest, NamedArgumentRangeExpanded) {
    ASSERT_TRUE(Parse("f(a=1);"));
    std::vector<AstNodePtr> nodes = TermToAstConverter::termToAst(ast, m_ctx);
    ASSERT_EQ(1, nodes.size());
    auto* call = dynamic_cast<CallExpr*>(nodes[0].get());
    ASSERT_TRUE(call);
    ASSERT_TRUE(call->m_args && call->m_args->size() == 1);
    auto* arg = dynamic_cast<CallArgument*>(call->m_args->at(0).get());
    ASSERT_TRUE(arg) << "named argument a=1 must convert to CallArgument";
    // range покрывает "a=1" (имя + оператор + значение).
    ASSERT_EQ("a=1", m_ctx.source().textOf(arg->range())) << "named-arg range must cover name=value";
}
TEST_F(ParserTest, OptionalMarkerProducesOptionalAttribute) {
    // `x?` и `@[optional@]` — один и тот же факт: builtin-атрибут optional на AST VarDecl.
    for (const char* src : {"x? : Int32 := 5;", "x? := 5;", "x? : &*Int32 := _;", "x? : &*Int32 := 5;", "x? : &?Int32 := _;", "x? : *Int32 := _;",
                            "x? : Int32[4] := _;", "@[optional@] x : Int32 := 5;", "@[optional@] x := 5;"}) {
        m_ctx.diag().clear();
        ASSERT_TRUE(Parse(src)) << src;
        ASSERT_EQ(0, m_ctx.diag().errorCount()) << src;
        std::vector<AstNodePtr> nodes = TermToAstConverter::termToAst(ast, m_ctx);
        ASSERT_FALSE(nodes.empty()) << src;
        auto* vd = dynamic_cast<VarDecl*>(nodes[0].get());
        ASSERT_TRUE(vd) << src;
        EXPECT_TRUE(vd->has_attr(m_ctx.attrs(), attr::Optional)) << src;
    }
    // Старый синтаксис удалён: диагностируется как ошибка, AST не строится.
    m_ctx.diag().clear();
    Parse("x : ?Int32 := 5;");
    EXPECT_GT(m_ctx.diag().errorCount(), 0);
}

// Атрибут объявления типа с именем-с-':' ставится ПОСЛЕ двоеточия (`: @[attr@] Name ...`):
// продукция `type_class: COLON attr name_no_attr` привязывает атрибут к имя-терму слева — это
// канонический носитель метки объявления типа. ПРЕФИКСНАЯ форма `@[attr@] :Name` — синтаксическая
// ошибка (атрибут-префикс относится к оператору, а не к типу).
TEST_F(ParserTest, AttributeOnColonNameDeclarationAttachesToTypeName) {
    const char* alias_src = ": @[awaitable@] Alias ::- :Int32;";
    ASSERT_TRUE(Parse(alias_src)) << alias_src;
    ASSERT_EQ(0, m_ctx.diag().errorCount()) << alias_src;
    std::vector<AstNodePtr> alias_nodes = TermToAstConverter::termToAst(ast, m_ctx);
    ASSERT_EQ(1u, alias_nodes.size()) << alias_src;
    auto* alias = dynamic_cast<Binary*>(alias_nodes[0].get());
    ASSERT_TRUE(alias != nullptr) << alias_src;
    ASSERT_TRUE(alias->m_left != nullptr) << alias_src;
    auto* alias_name = dynamic_cast<AstNodeAttr*>(alias->m_left.get());
    ASSERT_TRUE(alias_name != nullptr) << alias_src;
    EXPECT_TRUE(alias_name->has_attr(m_ctx.attrs(), attr::Awaitable)) << "marker must land on the type name";

    m_ctx.diag().clear();
    const char* record_src = ": @[coroutine@] Point ::= :Struct{ f():Int32 := { }; };";
    ASSERT_TRUE(Parse(record_src)) << record_src;
    ASSERT_EQ(0, m_ctx.diag().errorCount()) << record_src;
    std::vector<AstNodePtr> record_nodes = TermToAstConverter::termToAst(ast, m_ctx);
    ASSERT_EQ(1u, record_nodes.size()) << record_src;
    auto* record = dynamic_cast<Binary*>(record_nodes[0].get());
    ASSERT_TRUE(record != nullptr) << record_src;
    ASSERT_TRUE(record->m_left != nullptr) << record_src;
    auto* record_name = dynamic_cast<AstNodeAttr*>(record->m_left.get());
    ASSERT_TRUE(record_name != nullptr) << record_src;
    EXPECT_TRUE(record_name->has_attr(m_ctx.attrs(), attr::Coroutine)) << "marker must land on the type name";

    m_ctx.diag().clear();
    Parse("@[awaitable@] :Alias ::- :Int32;");
    EXPECT_GT(m_ctx.diag().errorCount(), 0) << "attribute prefix before ':Name' is not a declaration form";
}

// Равнозначное закрытие атрибута `]` (без '@'): привязка к имени-носителю та же, что у `@]`.
// Неканоническая форма даёт -Wsigil; префиксная форма `@[attr@] :Name` остаётся ошибкой.
TEST_F(ParserTest, AttributeBareClosingEquivalence) {
    const char* alias_src = ": @[awaitable] Alias ::- :Int32;";
    ASSERT_TRUE(Parse(alias_src)) << alias_src;
    ASSERT_EQ(0, m_ctx.diag().errorCount()) << alias_src;
    EXPECT_GT(m_ctx.diag().warningCount(), 0) << "-Wsigil must report the missing '@' before the closing bracket";
    std::vector<AstNodePtr> alias_nodes = TermToAstConverter::termToAst(ast, m_ctx);
    ASSERT_EQ(1u, alias_nodes.size()) << alias_src;
    auto* alias = dynamic_cast<Binary*>(alias_nodes[0].get());
    ASSERT_TRUE(alias != nullptr) << alias_src;
    ASSERT_TRUE(alias->m_left != nullptr) << alias_src;
    auto* alias_name = dynamic_cast<AstNodeAttr*>(alias->m_left.get());
    ASSERT_TRUE(alias_name != nullptr) << alias_src;
    EXPECT_TRUE(alias_name->has_attr(m_ctx.attrs(), attr::Awaitable)) << "marker must land on the type name";

    m_ctx.diag().clear();
    const char* record_src = ": @[coroutine] Point ::= :Struct{ f():Int32 := { }; };";
    ASSERT_TRUE(Parse(record_src)) << record_src;
    ASSERT_EQ(0, m_ctx.diag().errorCount()) << record_src;
    std::vector<AstNodePtr> record_nodes = TermToAstConverter::termToAst(ast, m_ctx);
    ASSERT_EQ(1u, record_nodes.size()) << record_src;
    auto* record = dynamic_cast<Binary*>(record_nodes[0].get());
    ASSERT_TRUE(record != nullptr) << record_src;
    ASSERT_TRUE(record->m_left != nullptr) << record_src;
    auto* record_name = dynamic_cast<AstNodeAttr*>(record->m_left.get());
    ASSERT_TRUE(record_name != nullptr) << record_src;
    EXPECT_TRUE(record_name->has_attr(m_ctx.attrs(), attr::Coroutine)) << "marker must land on the type name";

    m_ctx.diag().clear();
    Parse("@[awaitable] :Alias ::- :Int32;");
    EXPECT_GT(m_ctx.diag().errorCount(), 0) << "attribute prefix before ':Name' is not a declaration form";
}
