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
        const OperatorInfo* op = findOperatorOfArity(s, Arity::kBinary);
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
    const OperatorInfo* call = findOperatorOfArity("()", Arity::kCall);
    ASSERT_NE(call, nullptr);
    EXPECT_EQ(call->symbol, "()");
    EXPECT_EQ(call->arity, Arity::kCall);
    EXPECT_TRUE(call->allowMember);
    EXPECT_FALSE(call->allowFree); // C++: operator() не бывает свободным

    const OperatorInfo* index = findOperatorOfArity("[]", Arity::kIndex);
    ASSERT_NE(index, nullptr);
    EXPECT_EQ(index->symbol, "[]");
    EXPECT_EQ(index->arity, Arity::kIndex);
    EXPECT_TRUE(index->allowMember);
    EXPECT_FALSE(index->allowFree); // C++: operator[] не бывает свободным
}

TEST(OperatorRegistryTest, UnaryAndIncDec) {
    const OperatorInfo* deref = findOperatorOfArity("*", Arity::kUnary);
    ASSERT_NE(deref, nullptr);
    EXPECT_EQ(deref->symbol, "*");
    EXPECT_EQ(deref->arity, Arity::kUnary);
    EXPECT_TRUE(deref->allowMember);
    EXPECT_TRUE(deref->allowFree);

    for (const std::string_view s : {std::string_view("++"), std::string_view("--")}) {
        const OperatorInfo* op = findOperatorOfArity(s, Arity::kIncDec);
        ASSERT_NE(op, nullptr) << s;
        EXPECT_EQ(op->symbol, s);
        EXPECT_EQ(op->arity, Arity::kIncDec);
        EXPECT_TRUE(op->allowMember);
        EXPECT_TRUE(op->allowFree); // C++: свободные operator++(T&)/operator++(T&, int) разрешены
        EXPECT_TRUE(isIncDecOperator(s)) << s;
    }
    EXPECT_FALSE(isIncDecOperator("*"));
}

TEST(OperatorRegistryTest, NotImplementedSymbols) {
    const std::string_view symbols[] = {"<=>", "&&", "||", "=", "&", "|", "^", "~", "!", "->", "new", ",", "hello", ""};
    for (const std::string_view s : symbols) {
        for (const Arity a : {Arity::kUnary, Arity::kBinary, Arity::kCall, Arity::kIndex, Arity::kIncDec}) {
            EXPECT_EQ(findOperatorOfArity(s, a), nullptr) << s;
        }
        EXPECT_FALSE(isImplementedOperator(s)) << s;
        EXPECT_TRUE(functionNameOfSymbol(s).empty()) << s;
        EXPECT_TRUE(symbolOfFunction(s).empty()) << s;
    }
}

/// Арифметика/битовые/унарные перегружаемые операторы (member+free, kBinary/kUnary).
TEST(OperatorRegistryTest, ArithmeticBitwiseUnary) {
    const struct {
        std::string_view symbol;
        std::string_view fn;
        Arity arity;
    } cases[] = {
        {"+", "_add_", Arity::kBinary},       {"-", "_sub_", Arity::kBinary},   {"*", "_mul_", Arity::kBinary},    {"/", "_div_", Arity::kBinary},
        {"//", "_floordiv_", Arity::kBinary}, {"%", "_mod_", Arity::kBinary},   {".&.", "_and_", Arity::kBinary},  {".|.", "_or_", Arity::kBinary},
        {".^.", "_xor_", Arity::kBinary},     {".<.", "_shl_", Arity::kBinary}, {".>>.", "_shr_", Arity::kBinary}, {".>.", "_lshr_", Arity::kBinary},
    };
    for (const auto& c : cases) {
        const OperatorInfo* op = findOperatorOfArity(c.symbol, c.arity);
        ASSERT_NE(op, nullptr) << c.symbol;
        EXPECT_EQ(op->functionName, c.fn) << c.symbol;
        EXPECT_TRUE(op->allowMember) << c.symbol;
        EXPECT_TRUE(op->allowFree) << c.symbol;
        EXPECT_EQ(functionNameOfSymbolOfArity(c.symbol, c.arity), c.fn) << c.symbol;
    }
    // Унарные (совпадают по глифу с бинарными): арность различает запись.
    EXPECT_EQ(functionNameOfSymbolOfArity("-", Arity::kUnary), "_neg_");
    EXPECT_EQ(functionNameOfSymbolOfArity("-", Arity::kBinary), "_sub_");
    EXPECT_EQ(functionNameOfSymbolOfArity("+", Arity::kUnary), "_pos_");
    EXPECT_EQ(functionNameOfSymbolOfArity("+", Arity::kBinary), "_add_");
    EXPECT_EQ(functionNameOfSymbolOfArity("*", Arity::kUnary), "_deref_");
    EXPECT_EQ(functionNameOfSymbolOfArity("*", Arity::kBinary), "_mul_");
    EXPECT_EQ(functionNameOfSymbolOfArity(".~.", Arity::kUnary), "_invert_");
    // Составное присваивание (`+=` …) — объявляемый мутирующий оператор.
    EXPECT_EQ(functionNameOfSymbolOfArity("+=", Arity::kBinary), "_iadd_");
    EXPECT_EQ(functionNameOfSymbolOfArity("-=", Arity::kBinary), "_isub_");
    EXPECT_EQ(functionNameOfSymbolOfArity("*=", Arity::kBinary), "_imul_");
    EXPECT_EQ(functionNameOfSymbolOfArity("/=", Arity::kBinary), "_idiv_");
    EXPECT_EQ(functionNameOfSymbolOfArity("//=", Arity::kBinary), "_ifloordiv_");
    EXPECT_EQ(functionNameOfSymbolOfArity("%=", Arity::kBinary), "_imod_");
}

/// C++-написание — целевой кодек контракта бэкенда ([target.facts-owner]), не языковой реестр.
TEST(OperatorRegistryTest, CppNames) {
    EXPECT_EQ(TargetContract::cppOperatorName("=="), "operator==");
    EXPECT_EQ(TargetContract::cppOperatorName("!="), "operator!=");
    EXPECT_EQ(TargetContract::cppOperatorName("()"), "operator()");
    EXPECT_EQ(TargetContract::cppOperatorName("[]"), "operator[]");
    EXPECT_EQ(TargetContract::cppOperatorName("*"), "operator*");
    EXPECT_EQ(TargetContract::cppOperatorName("++"), "operator++");
    EXPECT_EQ(TargetContract::cppOperatorName("--"), "operator--");
    // Точечные trust-глифы битовых/сдвиговых → C++-глифы без точек.
    EXPECT_EQ(TargetContract::cppOperatorName("+"), "operator+");
    EXPECT_EQ(TargetContract::cppOperatorName("/"), "operator/");
    EXPECT_EQ(TargetContract::cppOperatorName("%"), "operator%");
    EXPECT_EQ(TargetContract::cppOperatorName(".&."), "operator&");
    EXPECT_EQ(TargetContract::cppOperatorName(".|."), "operator|");
    EXPECT_EQ(TargetContract::cppOperatorName(".^."), "operator^");
    EXPECT_EQ(TargetContract::cppOperatorName(".<."), "operator<<");
    EXPECT_EQ(TargetContract::cppOperatorName(".>>."), "operator>>");
    // `.>.` (`_lshr_`): C++ не различает логический/арифметический `>>` → `operator<>`-формы нет,
    // точка вызова — именованная реализация `trust::_lshr_` (чтобы не конфликтовать с `.>>.`).
    EXPECT_EQ(TargetContract::cppOperatorName(".>."), "_lshr_");
    EXPECT_FALSE(TargetContract::cppOperatorHasCppForm(".>."));
    EXPECT_TRUE(TargetContract::cppOperatorHasCppForm(".>>."));
    EXPECT_EQ(TargetContract::cppOperatorImplName("_lshr_"), "_lshr_");
    EXPECT_EQ(TargetContract::cppOperatorName(".~."), "operator~");
    // Операторы без C++-аналога (`//`/`//=`): `operator…` не существует — именованная реализация.
    EXPECT_EQ(TargetContract::cppOperatorName("//"), "_floordiv_");
    EXPECT_EQ(TargetContract::cppOperatorName("//="), "_ifloordiv_");
    // Инфиксный C++-глиф (единый владелец trust-глиф → C++-глиф); `//`/`//=` — нет C++-глифа.
    EXPECT_EQ(TargetContract::cppOperatorGlyph("+"), "+");
    EXPECT_EQ(TargetContract::cppOperatorGlyph(".&."), "&");
    EXPECT_EQ(TargetContract::cppOperatorGlyph(".<."), "<<");
    EXPECT_EQ(TargetContract::cppOperatorGlyph(".>>."), ">>");
    EXPECT_EQ(TargetContract::cppOperatorGlyph(".>."), ">>");
    EXPECT_TRUE(TargetContract::cppOperatorGlyph("//").empty());
    EXPECT_TRUE(TargetContract::cppOperatorGlyph("//=").empty());
}

TEST(OperatorRegistryTest, DunderNames) {
    const OperatorInfo* eq = findByFunctionName("_eq_");
    ASSERT_NE(eq, nullptr);
    EXPECT_EQ(eq->symbol, "==");
    EXPECT_EQ(TargetContract::cppOperatorName(symbolOfFunction("_eq_")), "operator==");
    EXPECT_EQ(symbolOfFunction("_getitem_"), "[]");
    EXPECT_EQ(functionNameOfSymbol("[]"), "_getitem_");
    EXPECT_TRUE(isSystemName("_eq_"));
    EXPECT_FALSE(isSystemName("_lambda_0_1")); // внутреннее имя без хвостового '__'
    EXPECT_FALSE(isSystemName("plain"));
    EXPECT_TRUE(isOperatorFunctionName("_call_"));
    EXPECT_FALSE(isOperatorFunctionName("_frob_"));
}

TEST(OperatorRegistryTest, StrictEqualityOperators) {
    // `===`/`!==` — обычные ОПЕРАТОРЫ реестра (dunder `_eqexact_`/`_neexact_`, kBinary, member+free).
    // Нет C++-аналога: cppOperatorName → именованная реализация; глиф — встроенный `==`/`!=`.
    for (const auto& [symbol, fn] :
         {std::pair<std::string_view, std::string_view>{"===", "_eqexact_"}, std::pair<std::string_view, std::string_view>{"!==", "_neexact_"}}) {
        const OperatorInfo* op = findOperatorOfArity(symbol, Arity::kBinary);
        ASSERT_NE(op, nullptr) << symbol;
        EXPECT_EQ(op->functionName, fn) << symbol;
        EXPECT_TRUE(op->allowMember) << symbol;
        EXPECT_TRUE(op->allowFree) << symbol;
        EXPECT_FALSE(TargetContract::cppOperatorHasCppForm(symbol)) << symbol;
    }
    EXPECT_EQ(TargetContract::cppOperatorImplName("_eqexact_"), "_eqexact_");
    EXPECT_EQ(TargetContract::cppOperatorImplName("_neexact_"), "_neexact_");
    EXPECT_EQ(TargetContract::cppOperatorName("==="), "_eqexact_");
    EXPECT_EQ(TargetContract::cppOperatorName("!=="), "_neexact_");
    EXPECT_EQ(TargetContract::cppOperatorGlyph("==="), "==");
    EXPECT_EQ(TargetContract::cppOperatorGlyph("!=="), "!=");
}

TEST(OperatorRegistryTest, ImplNamesFromDunder) {
    // Именованная реализация оператора — его СОБСТВЕННОЕ системное имя (dunder), без префикса
    // `trust_`; изоляция — `namespace trust` (кодоген). Единственный источник — `target`.
    EXPECT_EQ(TargetContract::cppOperatorImplName("_add_"), "_add_");
    EXPECT_EQ(TargetContract::cppOperatorImplName("_floordiv_"), "_floordiv_");
    EXPECT_EQ(TargetContract::cppOperatorImplName("_getitem_"), "_getitem_");
    EXPECT_EQ(TargetContract::cppOperatorImplName("_eq_"), "_eq_");
    EXPECT_EQ(TargetContract::cppOperatorImplName("_iadd_"), "_iadd_");
}

TEST(OperatorRegistryTest, SymbolOfFunctionEmptyForNonOperator) {
    EXPECT_TRUE(symbolOfFunction("_frob_").empty());
    EXPECT_TRUE(symbolOfFunction("plain").empty());
    EXPECT_TRUE(symbolOfFunction("").empty());
}

TEST(OperatorRegistryTest, FunctionNameHelpers) {
    EXPECT_EQ(indexFunctionName(), "_getitem_");
    EXPECT_EQ(callFunctionName(), "_call_");
}

TEST(OperatorRegistryTest, ParamCountByArityAndForm) {
    EXPECT_EQ(operatorParamCount(Arity::kUnary, true), std::optional<size_t>{0u});
    EXPECT_EQ(operatorParamCount(Arity::kUnary, false), std::optional<size_t>{1u});
    EXPECT_EQ(operatorParamCount(Arity::kBinary, true), std::optional<size_t>{1u});
    EXPECT_EQ(operatorParamCount(Arity::kBinary, false), std::optional<size_t>{2u});
    EXPECT_FALSE(operatorParamCount(Arity::kIndex, true).has_value()); // `[]` вариадический (1..N)
    EXPECT_EQ(operatorMinParamCount(Arity::kIndex, true), std::optional<size_t>{1u});
    EXPECT_FALSE(operatorParamCount(Arity::kCall, true).has_value());
    EXPECT_FALSE(operatorMinParamCount(Arity::kCall, true).has_value()); // `()` минимум не ограничен
    EXPECT_FALSE(operatorParamCount(Arity::kIncDec, false).has_value());
}

/// Исчерпывающая согласованность реестра (единый источник): КАЖДАЯ запись проверяется
/// (1) имя <-> символ+арность и (2) символ <-> BinaryOp-глиф выражения.
TEST(OperatorRegistryTest, EveryEntryIsSelfConsistentAndExpressible) {
    for (const OperatorInfo& op : kImplementedOperators) {
        // (1) Системное имя <-> символ и арность (иначе запись недостижима одним из ключей).
        const OperatorInfo* byName = findByFunctionName(op.functionName);
        ASSERT_NE(byName, nullptr) << op.functionName;
        EXPECT_EQ(byName->symbol, op.symbol) << op.functionName;
        const OperatorInfo* bySym = findOperatorOfArity(op.symbol, op.arity);
        ASSERT_NE(bySym, nullptr) << op.symbol;
        EXPECT_EQ(bySym->functionName, op.functionName) << op.symbol;

        // (2) Символ — либо BinaryOp-глиф выражения, либо скобочные/инкрементные формы
        //     (`()`/`[]`/`++`/`--`), которые не являются бинарными выражениями.
        const bool incDec = (op.symbol == spell::kInc || op.symbol == spell::kDec);
        const bool callForm = (op.symbol == spell::kCall);
        // Форма ЗАПИСИ по подписке (`[]:=` — `_setitem_`): синтаксис в выражениях — `a[k] = v`,
        // отдельного глифа-выражения НЕТ (как `[]`/`()`); строка служит ключом реестра.
        const bool subscriptWrite = (op.symbol == spell::kSetItem);
        if (op.symbol == spell::kIndex) {
            // `[]` — операторная форма индекса; AST-opcode кодирует ОТКРЫВАЮЩУЮ скобку `[`.
            // Единственная проекция между ними — эта пара констант (не «немой» пропуск).
            EXPECT_EQ(binaryOpSpelling(BinaryOp::Index), spell::kIndexOpen) << op.symbol;
            EXPECT_EQ(parseBinaryOp(spell::kIndexOpen), BinaryOp::Index) << op.symbol;
        } else if (!callForm && !incDec && !subscriptWrite) {
            const BinaryOp parsed = parseBinaryOp(op.symbol);
            ASSERT_NE(parsed, BinaryOp::None) << op.symbol;
            // Round-trip: глиф реестра == глиф AST-opcode (единый лист `TRUST_BINARY_OP_SPELLINGS`).
            EXPECT_EQ(binaryOpSpelling(parsed), op.symbol) << op.symbol;
        }
    }
}

} // namespace
} // namespace trust::op
