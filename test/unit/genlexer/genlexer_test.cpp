// Юнит-тесты генератора: разбор описания flex, регулярные выражения, автомат.
#include <gtest/gtest.h>

#include <set>
#include <string>
#include <vector>

#include "syntax/genlexer/dfa.hpp"
#include "syntax/genlexer/emit.hpp"
#include "syntax/genlexer/parse_flex.hpp"
#include "syntax/genlexer/regex.hpp"

namespace {

// Независимый оракул семантики сканера (longest match, приоритет по номеру правила).
// Намеренно отдельная реализация от генерируемого TrustLang-кода: интеграционный тест
// сверяет оба пути, а этот используется для проверки таблиц автомата.
struct Match {
    int rule = -1;
    int length = 0;
};

Match simulate(const lexgen::LexSpec& spec, const lexgen::Dfa& dfa, int condition, std::string_view input, std::size_t pos) {
    int state = dfa.startByCondition[static_cast<std::size_t>(condition)];
    Match best;
    std::size_t cursor = pos;
    while (cursor < input.size() && state >= 0) {
        const int next = lexgen::transitionOf(dfa, state, static_cast<unsigned char>(input[cursor]));
        if (next < 0) {
            break;
        }
        state = next;
        ++cursor;
        const int rule = dfa.accept[static_cast<std::size_t>(state)];
        if (rule >= 0) {
            best.rule = rule;
            best.length = static_cast<int>(cursor - pos);
        }
    }
    (void)spec;
    return best;
}

std::string patternOf(const lexgen::LexSpec& spec, int rule) {
    return spec.rules[static_cast<std::size_t>(rule)].patternText;
}

} // namespace

TEST(LexgenParse, MinimalSpecHasInitialAndRule) {
    const lexgen::LexSpec spec = lexgen::parseFlexText(R"(
%%
"a"  { }
%%
)",
                                                       "<test>");
    ASSERT_EQ(spec.conditions.size(), 1U);
    EXPECT_EQ(spec.conditions.front().name, "INITIAL");
    ASSERT_EQ(spec.rules.size(), 1U);
    EXPECT_EQ(spec.rules.front().patternText, "\"a\"");
    EXPECT_EQ(spec.rules.front().kind, lexgen::ActionKind::Skip);
}

TEST(LexgenParse, TokenActionIsExtracted) {
    const lexgen::LexSpec spec = lexgen::parseFlexText(R"(
%%
"+"   YY_TOKEN(PLUS);
"++"  YY_TOKEN(OP_INC);
%%
)",
                                                       "<test>");
    ASSERT_EQ(spec.rules.size(), 2U);
    EXPECT_EQ(spec.rules[0].kind, lexgen::ActionKind::Token);
    EXPECT_EQ(spec.tokenNames[static_cast<std::size_t>(spec.rules[0].tokenId)], "PLUS");
    EXPECT_EQ(spec.tokenNames[static_cast<std::size_t>(spec.rules[1].tokenId)], "OP_INC");
}

TEST(LexgenParse, StateBlockAndEof) {
    const lexgen::LexSpec spec = lexgen::parseFlexText(R"(
%x state_COMMENT
%%
"/*"   { yy_push_state(state_COMMENT); }
<state_COMMENT>{
  "*/"   { yy_pop_state(); }
  <<EOF>> { yyterminate(); }
}
"a"    YY_TOKEN(NAME);
%%
)",
                                                       "<test>");
    ASSERT_EQ(spec.conditions.size(), 2U);
    EXPECT_EQ(spec.conditions[1].name, "state_COMMENT");
    EXPECT_TRUE(spec.conditions[1].exclusive);
    ASSERT_EQ(spec.rules.size(), 3U);
    EXPECT_EQ(spec.rules[0].stateOp, lexgen::StateOp::Push);
    EXPECT_EQ(spec.rules[0].kind, lexgen::ActionKind::Skip);
    EXPECT_EQ(spec.rules[0].stateArg, spec.conditions[1].id);
    EXPECT_EQ(spec.rules[1].stateOp, lexgen::StateOp::Pop);
    EXPECT_FALSE(spec.rules[1].startStates.empty());
    EXPECT_EQ(spec.rules[1].startStates.front(), spec.conditions[1].id);
    ASSERT_EQ(spec.eofRules.size(), 1U);
    EXPECT_EQ(spec.eofRules.front().kind, lexgen::ActionKind::Terminate);
}

TEST(LexgenParse, RejectsUnterminatedPrologue) {
    EXPECT_THROW(lexgen::parseFlexText("%{\nint x;\n%%\n\"a\" { }\n%%\n", "<test>"), lexgen::SpecError);
}

TEST(LexgenParse, RejectsRuleWithoutAction) {
    EXPECT_THROW(lexgen::parseFlexText("%%\n\"a\"\n%%\n", "<test>"), lexgen::SpecError);
}

TEST(LexgenRegex, ClassesAndQuantifiers) {
    lexgen::Nfa nfa;
    const auto root = lexgen::parseRegex("[a-z]+", {}, "test");
    const int start = lexgen::nfaAddRule(nfa, 0, root);
    EXPECT_GE(start, 0);
}

TEST(LexgenRegex, RejectsUndefinedDefinition) {
    EXPECT_THROW(lexgen::parseRegex("{missing}", {}, "test"), lexgen::SpecError);
}

TEST(LexgenRegex, RejectsBoundedRepetition) {
    EXPECT_THROW(lexgen::parseRegex("a{2,3}", {}, "test"), lexgen::SpecError);
}

TEST(LexgenDfa, LongestMatchWins) {
    const lexgen::LexSpec spec = lexgen::parseFlexText(R"(
%%
"<"   YY_TOKEN(LT);
"<="  YY_TOKEN(LE);
%%
)",
                                                       "<test>");
    lexgen::Nfa nfa;
    const lexgen::Dfa dfa = lexgen::buildDfa(nfa, spec);
    const int initial = spec.conditions.front().id;
    const Match le = simulate(spec, dfa, initial, "<=", 0);
    EXPECT_EQ(le.length, 2);
    EXPECT_EQ(patternOf(spec, le.rule), "\"<=\"");
    const Match lt = simulate(spec, dfa, initial, "<", 0);
    EXPECT_EQ(lt.length, 1);
    EXPECT_EQ(patternOf(spec, lt.rule), "\"<\"");
}

TEST(LexgenDfa, EarlierRuleWinsOnEqualLength) {
    const lexgen::LexSpec spec = lexgen::parseFlexText(R"(
%%
[a-z]+  YY_TOKEN(NAME);
if      YY_TOKEN(IF);
%%
)",
                                                       "<test>");
    lexgen::Nfa nfa;
    const lexgen::Dfa dfa = lexgen::buildDfa(nfa, spec);
    const int initial = spec.conditions.front().id;
    const Match match = simulate(spec, dfa, initial, "if", 0);
    EXPECT_EQ(match.length, 2);
    EXPECT_EQ(patternOf(spec, match.rule), "[a-z]+");
}

TEST(LexgenDfa, NoAcceptingStateMeansNoMatch) {
    const lexgen::LexSpec spec = lexgen::parseFlexText(R"(
%%
[a-z]+  YY_TOKEN(NAME);
%%
)",
                                                       "<test>");
    lexgen::Nfa nfa;
    const lexgen::Dfa dfa = lexgen::buildDfa(nfa, spec);
    const int initial = spec.conditions.front().id;
    const Match match = simulate(spec, dfa, initial, "123", 0);
    EXPECT_EQ(match.rule, -1);
}

TEST(LexgenDfa, EmptyMatchRuleIsRejected) {
    const lexgen::LexSpec spec = lexgen::parseFlexText(R"(
%%
a*  YY_TOKEN(NAME);
%%
)",
                                                       "<test>");
    lexgen::Nfa nfa;
    EXPECT_THROW(lexgen::buildDfa(nfa, spec), lexgen::SpecError);
}

TEST(LexgenReal, ParsesTrustLangLexer) {
    const lexgen::LexSpec spec = lexgen::parseFlexFile(LEXGEN_REAL_LEXER);
    // INITIAL + исключительные стартовые состояния из lexer.l (число эволюционирует с лексером;
    // проверяем инвариант «есть INITIAL и хотя бы 9 стартовых состояний»).
    EXPECT_GE(spec.conditions.size(), 10U);
    EXPECT_GE(spec.rules.size(), 200U);
    EXPECT_FALSE(spec.eofRules.empty());
    EXPECT_FALSE(spec.tokenNames.empty());
    EXPECT_GT(spec.definitions.size(), 10U);
}

TEST(LexgenReal, TrustLangAutomatonMatchesLexemes) {
    const lexgen::LexSpec spec = lexgen::parseFlexFile(LEXGEN_REAL_LEXER);
    lexgen::Nfa nfa;
    const lexgen::Dfa dfa = lexgen::buildDfa(nfa, spec);
    const int initial = spec.conditionId("INITIAL");

    const Match name = simulate(spec, dfa, initial, "abc", 0);
    ASSERT_GE(name.rule, 0);
    EXPECT_EQ(name.length, 3);

    const Match integer = simulate(spec, dfa, initial, "12345", 0);
    ASSERT_GE(integer.rule, 0);
    EXPECT_EQ(integer.length, 5);

    const Match plus = simulate(spec, dfa, initial, "++", 0);
    ASSERT_GE(plus.rule, 0);
    EXPECT_EQ(plus.length, 2);
    EXPECT_EQ(spec.rules[static_cast<std::size_t>(plus.rule)].kind, lexgen::ActionKind::Token);
}
TEST(LexgenParse, TokenRegisterAcrossRules) {
    const lexgen::LexSpec spec = lexgen::parseFlexText(R"(
%x state_STR
%%
\"      { BEGIN(state_STR); m_string_token = token::STRCHAR; }
<state_STR>{
\"      { BEGIN(INITIAL); return m_string_token; }
.       ;
}
%%
)",
                                                       "<test>");
    ASSERT_EQ(spec.tokenRegisters.size(), 1U);
    EXPECT_EQ(spec.tokenRegisters.front(), "m_string_token");
    EXPECT_EQ(spec.rules[0].setReg, 0);
    EXPECT_EQ(spec.rules[0].kind, lexgen::ActionKind::Skip);
    EXPECT_GE(spec.rules[1].emitReg, 0);
    EXPECT_EQ(spec.rules[1].kind, lexgen::ActionKind::Token);
}

TEST(LexgenParse, ReturnTokenLiteralIsToken) {
    const lexgen::LexSpec spec = lexgen::parseFlexText(R"(
%%
[0-9]+  { buildNumber(); return token::INTEGER; }
%%
)",
                                                       "<test>");
    ASSERT_EQ(spec.rules.size(), 1U);
    EXPECT_EQ(spec.rules[0].kind, lexgen::ActionKind::Token);
    EXPECT_EQ(spec.tokenNames[static_cast<std::size_t>(spec.rules[0].tokenId)], "INTEGER");
}

TEST(LexgenParse, PopAndTokenTogether) {
    const lexgen::LexSpec spec = lexgen::parseFlexText(R"(
%x state_S
%%
<state_S>{
\"   { yy_pop_state(); YY_TOKEN(STRCHAR); }
}
%%
)",
                                                       "<test>");
    ASSERT_EQ(spec.rules.size(), 1U);
    EXPECT_EQ(spec.rules[0].stateOp, lexgen::StateOp::Pop);
    EXPECT_EQ(spec.rules[0].kind, lexgen::ActionKind::Token);
}

TEST(LexgenEmit, DeterministicAndSelfContained) {
    const std::string text = R"(
%%
[a-z]+  YY_TOKEN(NAME);
%%
)";
    const lexgen::LexSpec first = lexgen::parseFlexText(text, "<test>");
    lexgen::Nfa nfaFirst;
    const lexgen::Dfa dfaFirst = lexgen::buildDfa(nfaFirst, first);
    const std::string emittedFirst = lexgen::emitTrustLang(first, dfaFirst);

    const lexgen::LexSpec second = lexgen::parseFlexText(text, "<test>");
    lexgen::Nfa nfaSecond;
    const lexgen::Dfa dfaSecond = lexgen::buildDfa(nfaSecond, second);
    const std::string emittedSecond = lexgen::emitTrustLang(second, dfaSecond);

    EXPECT_EQ(emittedFirst, emittedSecond);
    EXPECT_NE(emittedFirst.find("classOf"), std::string::npos);
    EXPECT_NE(emittedFirst.find("scanNext"), std::string::npos);
    EXPECT_NE(emittedFirst.find("@main"), std::string::npos);
}
namespace {

// Токены в ЛЕКСИЧЕСКОМ порядке (обход входа longest-match'ем), только выдающие токен правила.
std::vector<std::string> tokenizeInOrder(const lexgen::LexSpec& spec, const lexgen::Dfa& dfa, int condition, std::string_view input) {
    std::vector<std::string> out;
    std::size_t pos = 0;
    while (pos < input.size()) {
        const Match match = simulate(spec, dfa, condition, input, pos);
        if (match.rule < 0 || match.length <= 0) {
            break;
        }
        const lexgen::Rule& rule = spec.rules[static_cast<std::size_t>(match.rule)];
        if (rule.kind == lexgen::ActionKind::Token && rule.tokenId >= 0) {
            out.push_back(spec.tokenNames[static_cast<std::size_t>(rule.tokenId)]);
        }
        pos += static_cast<std::size_t>(match.length);
    }
    return out;
}

} // namespace

TEST(LexgenEmit, HasShebangReaderAndTabFormat) {
    const lexgen::LexSpec spec = lexgen::parseFlexText("%%\n[a-z]+  YY_TOKEN(NAME);\n%%\n", "<test>");
    lexgen::Nfa nfa;
    const lexgen::Dfa dfa = lexgen::buildDfa(nfa, spec);
    const std::string module = lexgen::emitTrustLang(spec, dfa);
    EXPECT_NE(module.find("#!/usr/bin/env -S trustc --run"), std::string::npos);
    EXPECT_NE(module.find("%trust::readFile"), std::string::npos);
    EXPECT_NE(module.find("lexReadFile"), std::string::npos);
    EXPECT_NE(module.find("\"\\t{}\\n\""), std::string::npos);
}

TEST(LexgenReal, TokenOrderMatchesLexer) {
    // Реальный lexer.l TrustLang: автомат обязан выдавать ту же последовательность лексем в
    // ЛЕКСИЧЕСКОМ порядке, что лексер компилятора (имена токенов = TokenID).
    const lexgen::LexSpec spec = lexgen::parseFlexFile(LEXGEN_REAL_LEXER);
    lexgen::Nfa nfa;
    const lexgen::Dfa dfa = lexgen::buildDfa(nfa, spec);
    const int initial = spec.conditionId("INITIAL");
    const std::vector<std::string> tokens = tokenizeInOrder(spec, dfa, initial, "abc := 123;");
    EXPECT_EQ(tokens, (std::vector<std::string>{"NAME", "CREATE_NAME", "INTEGER", "SEMICOLON"}));
}
