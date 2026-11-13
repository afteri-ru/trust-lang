// test/unit/types/operator_registry_test.cpp
// Юнит-тесты реестра перегружаемых операторов (types/operator_registry.hpp):
// реализованный набор, арность, правила member/free; C++-написание — кодек контракта цели.

#include "types/call.hpp"
#include "types/type_system.hpp"
#include "types/names.hpp"
#include "session/context.hpp"
#include "ast/binary_op.hpp"
#include "target/target.hpp"
#include "utils/operator_spelling.hpp"
#include "gtest/gtest.h"

#include <optional>
#include <string_view>

namespace trust::op {
namespace {

TEST(OperatorRegistryTest, ImplementedComparisons) {
    const std::string_view symbols[] = {"==", "!=", "<", ">", "<=", ">="};
    for (const std::string_view s : symbols) {
        const OperatorInfo* op = findOperator(s);
        ASSERT_NE(op, nullptr) << s;
        EXPECT_EQ(op->symbol, s);
        EXPECT_EQ(op->arity, Arity::kBinary);
        // Сравнения допустимы и как член, и как свободная функция.
        EXPECT_TRUE(op->allowMember) << s;
        EXPECT_TRUE(op->allowFree) << s;
        EXPECT_TRUE(isImplementedOperator(s)) << s;
    }
}

TEST(OperatorRegistryTest, ImplementedCallAndIndexAreMemberOnly) {
    const OperatorInfo* call = findOperator("()");
    ASSERT_NE(call, nullptr);
    EXPECT_EQ(call->symbol, "()");
    EXPECT_EQ(call->arity, Arity::kCall);
    EXPECT_TRUE(call->allowMember);
    EXPECT_FALSE(call->allowFree); // C++: operator() не бывает свободным

    const OperatorInfo* index = findOperator("[]");
    ASSERT_NE(index, nullptr);
    EXPECT_EQ(index->symbol, "[]");
    EXPECT_EQ(index->arity, Arity::kIndex);
    EXPECT_TRUE(index->allowMember);
    EXPECT_FALSE(index->allowFree); // C++: operator[] не бывает свободным
}

TEST(OperatorRegistryTest, UnaryAndIncDec) {
    const OperatorInfo* deref = findOperator("*");
    ASSERT_NE(deref, nullptr);
    EXPECT_EQ(deref->symbol, "*");
    EXPECT_EQ(deref->arity, Arity::kUnary);
    EXPECT_TRUE(deref->allowMember);
    EXPECT_TRUE(deref->allowFree);

    for (const std::string_view s : {std::string_view("++"), std::string_view("--")}) {
        const OperatorInfo* op = findOperator(s);
        ASSERT_NE(op, nullptr) << s;
        EXPECT_EQ(op->symbol, s);
        EXPECT_EQ(op->arity, Arity::kIncDec);
        EXPECT_TRUE(op->allowMember);
        EXPECT_FALSE(op->allowFree);
        EXPECT_TRUE(isIncDecOperator(s)) << s;
    }
    EXPECT_FALSE(isIncDecOperator("*"));
}

TEST(OperatorRegistryTest, NotImplementedSymbols) {
    const std::string_view symbols[] = {"+", "-", "/", "%", "<=>", "&&", "||", "=", "&", "|", "^", "~", "!", "->", "new", ",", "hello", ""};
    for (const std::string_view s : symbols) {
        EXPECT_EQ(findOperator(s), nullptr) << s;
        EXPECT_FALSE(isImplementedOperator(s)) << s;
        EXPECT_TRUE(functionNameOfSymbol(s).empty()) << s;
        EXPECT_TRUE(symbolOfFunction(s).empty()) << s;
    }
}

/// C++-написание — целевой кодек контракта бэкенда (R37), не языковой реестр.
TEST(OperatorRegistryTest, CppNames) {
    EXPECT_EQ(TargetContract::cppOperatorName("=="), "operator==");
    EXPECT_EQ(TargetContract::cppOperatorName("!="), "operator!=");
    EXPECT_EQ(TargetContract::cppOperatorName("()"), "operator()");
    EXPECT_EQ(TargetContract::cppOperatorName("[]"), "operator[]");
    EXPECT_EQ(TargetContract::cppOperatorName("*"), "operator*");
    EXPECT_EQ(TargetContract::cppOperatorName("++"), "operator++");
    EXPECT_EQ(TargetContract::cppOperatorName("--"), "operator--");
}

TEST(OperatorRegistryTest, DunderNames) {
    const OperatorInfo* eq = findByFunctionName("__eq__");
    ASSERT_NE(eq, nullptr);
    EXPECT_EQ(eq->symbol, "==");
    EXPECT_EQ(TargetContract::cppOperatorName(symbolOfFunction("__eq__")), "operator==");
    EXPECT_EQ(symbolOfFunction("__getitem__"), "[]");
    EXPECT_EQ(functionNameOfSymbol("[]"), "__getitem__");
    EXPECT_TRUE(isSystemName("__eq__"));
    EXPECT_FALSE(isSystemName("__lambda__0_1")); // внутреннее имя без хвостового '__'
    EXPECT_FALSE(isSystemName("plain"));
    EXPECT_TRUE(isOperatorFunctionName("__call__"));
    EXPECT_FALSE(isOperatorFunctionName("__frob__"));
}

TEST(OperatorRegistryTest, Count) {
    EXPECT_EQ(kImplementedOperatorCount, 11u);
}


TEST(OperatorRegistryTest, SymbolOfFunctionEmptyForNonOperator) {
    EXPECT_TRUE(symbolOfFunction("__frob__").empty());
    EXPECT_TRUE(symbolOfFunction("plain").empty());
    EXPECT_TRUE(symbolOfFunction("").empty());
}

TEST(OperatorRegistryTest, FunctionNameHelpers) {
    EXPECT_EQ(indexFunctionName(), "__getitem__");
    EXPECT_EQ(callFunctionName(), "__call__");
}

TEST(OperatorRegistryTest, ParamCountByArityAndForm) {
    EXPECT_EQ(operatorParamCount(Arity::kUnary, true), std::optional<size_t>{0u});
    EXPECT_EQ(operatorParamCount(Arity::kUnary, false), std::optional<size_t>{1u});
    EXPECT_EQ(operatorParamCount(Arity::kBinary, true), std::optional<size_t>{1u});
    EXPECT_EQ(operatorParamCount(Arity::kBinary, false), std::optional<size_t>{2u});
    EXPECT_EQ(operatorParamCount(Arity::kIndex, true), std::optional<size_t>{1u});
    EXPECT_FALSE(operatorParamCount(Arity::kCall, true).has_value());
    EXPECT_FALSE(operatorParamCount(Arity::kIncDec, false).has_value());
}

// Согласованность единого листа глифов: AST-написание == символ реестра (пересечение множеств).
TEST(OperatorRegistryTest, GlyphsMatchAstSpellings) {
    const struct {
        BinaryOp op;
        std::string_view symbol;
    } pairs[] = {
        {BinaryOp::Eq, spell::kEq}, {BinaryOp::Ne, spell::kNe}, {BinaryOp::Lt, spell::kLt}, {BinaryOp::Gt, spell::kGt},
        {BinaryOp::Le, spell::kLe}, {BinaryOp::Ge, spell::kGe}, {BinaryOp::Mul, spell::kMul},
    };
    for (const auto& p : pairs) {
        const OperatorInfo* op = findOperator(p.symbol);
        ASSERT_NE(op, nullptr) << p.symbol;
        EXPECT_EQ(binaryOpSpelling(p.op), op->symbol) << p.symbol;
    }
}

} // namespace
} // namespace trust::op
