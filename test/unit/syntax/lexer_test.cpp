#include "syntax/lexer_test_fixture.hpp"

using namespace trust;
TEST_F(Lexer, Word) {
    ASSERT_EQ(1, TokenParse("alpha  "));
    EXPECT_EQ(1, Count(TermID::NAME));
    EXPECT_EQ("alpha", tokens[0]->getText());

    ASSERT_EQ(2, TokenParse("буквы    ещёЁ_99"));
    EXPECT_EQ(2, Count(TermID::NAME));
    EXPECT_EQ("буквы", tokens[0]->getText());
    EXPECT_EQ("ещёЁ_99", tokens[1]->getText());

    ASSERT_EQ(3, TokenParse("one two \t three"));
    EXPECT_EQ(3, Count(TermID::NAME));

    EXPECT_EQ("one", tokens[0]->getText()) << tokens[0]->getText();
    EXPECT_EQ("two", tokens[1]->getText()) << tokens[1]->getText();
    EXPECT_EQ("three", tokens[2]->getText()) << tokens[2]->getText();
}

// Закрытие атрибута: каноническое `@]` и равнозначное `]` (без '@') оба дают ATTR_COMPLETE.
TEST_F(Lexer, AttributeClosingBothForms) {
    ASSERT_EQ(3, TokenParse("@[awaitable@]"));
    EXPECT_EQ(1, Count(TermID::ATTRIBUTE));
    EXPECT_EQ(1, Count(TermID::NAME));
    EXPECT_EQ(1, Count(TermID::ATTR_COMPLETE));
    EXPECT_EQ(0, Count(TermID::RBRACKET));

    ctx.diag().clear();
    ASSERT_EQ(3, TokenParse("@[awaitable@]"));
    EXPECT_EQ(1, Count(TermID::ATTR_COMPLETE));
    EXPECT_EQ(0, Count(TermID::RBRACKET));
}

// `]` внутри параметров атрибута закрывает вложенный массив, а НЕ сам атрибут:
// ATTR_COMPLETE появляется только на внешнем `]`.
TEST_F(Lexer, AttributeNestedBracketDoesNotCloseAttribute) {
    ASSERT_EQ(9, TokenParse("@[x([1,])@]"));
    EXPECT_EQ(1, Count(TermID::ATTRIBUTE));
    EXPECT_EQ(1, Count(TermID::ATTR_COMPLETE));
    EXPECT_EQ(1, Count(TermID::RBRACKET));
}
TEST_F(Lexer, StringEmpty) {
    ASSERT_EQ(1, TokenParse("\"\""));
    EXPECT_EQ(1, Count(TermID::STRCHAR));
    EXPECT_EQ("", tokens[0]->getText()) << tokens[0]->getText();
}

TEST_F(Lexer, StringEmpty2) {
    ASSERT_EQ(1, TokenParse("''"));
    EXPECT_EQ(1, Count(TermID::STRTCHAR));
    EXPECT_EQ("", tokens[0]->getText()) << tokens[0]->getText();
}

TEST_F(Lexer, StringSimple) {
    ASSERT_EQ(1, TokenParse("\" \""));
    EXPECT_EQ(1, Count(TermID::STRCHAR));
    EXPECT_EQ(" ", tokens[0]->getText()) << tokens[0]->getText();
}

TEST_F(Lexer, StringSimple2) {
    ASSERT_EQ(1, TokenParse("' '"));
    EXPECT_EQ(1, Count(TermID::STRTCHAR));
    EXPECT_EQ(" ", tokens[0]->getText()) << tokens[0]->getText();
}

TEST_F(Lexer, FullString) {
    ASSERT_EQ(1, TokenParse("'  \t \xFF\r\\''"));
    EXPECT_EQ(1, Count(TermID::STRTCHAR));
    /* Esc-последовательности больше не декодируются лексером */
    /* Вход: '  \t \xFF\r\' '  → содержимое:   \t \xFF\r\' */
    EXPECT_EQ("  \t \xFF\r\\'", tokens[0]->getText()) << tokens[0]->getText();
}

TEST_F(Lexer, FullString2) {
    ASSERT_EQ(1, TokenParse("\"  \t \xFF\r\\\"\""));
    EXPECT_EQ(1, Count(TermID::STRCHAR));
    /* Esc-последовательности больше не декодируются лексером */
    /* Вход: "  \t \xFF\r\" "  → содержимое:   \t \xFF\r\" */
    EXPECT_EQ("  \t \xFF\r\\\"", tokens[0]->getText()) << tokens[0]->getText();
}

TEST_F(Lexer, StringApostropheInStrChar) {
    ASSERT_EQ(1, TokenParse("\"it's\""));
    EXPECT_EQ(1, Count(TermID::STRCHAR));
    EXPECT_EQ("it's", tokens[0]->getText()) << tokens[0]->getText();
}

TEST_F(Lexer, StringDoubleQuoteInStrWChar) {
    ASSERT_EQ(1, TokenParse("'say \"hi\"'"));
    EXPECT_EQ(1, Count(TermID::STRTCHAR));
    EXPECT_EQ("say \"hi\"", tokens[0]->getText()) << tokens[0]->getText();
}

TEST_F(Lexer, RawStringStrChar) {
    ASSERT_EQ(1, TokenParse("R\"(abc)\""));
    EXPECT_EQ(1, Count(TermID::STRCHAR));
    EXPECT_EQ("abc", tokens[0]->getText()) << tokens[0]->getText();
}

TEST_F(Lexer, RawStringStrWChar) {
    ASSERT_EQ(1, TokenParse("R'(abc)'"));
    EXPECT_EQ(1, Count(TermID::STRTCHAR));
    EXPECT_EQ("abc", tokens[0]->getText()) << tokens[0]->getText();
}

TEST_F(Lexer, PrefixedStringFamilies) {
    ASSERT_EQ(1, TokenParse("u8\"ab\""));
    EXPECT_EQ(1, Count(TermID::STRCHAR8));
    EXPECT_EQ("ab", tokens[0]->getText()) << tokens[0]->getText();

    ASSERT_EQ(1, TokenParse("u\"ab\""));
    EXPECT_EQ(1, Count(TermID::STRCHAR16));
    EXPECT_EQ("ab", tokens[0]->getText()) << tokens[0]->getText();

    ASSERT_EQ(1, TokenParse("U\"ab\""));
    EXPECT_EQ(1, Count(TermID::STRCHAR32));
    EXPECT_EQ("ab", tokens[0]->getText()) << tokens[0]->getText();

    ASSERT_EQ(1, TokenParse("L\"ab\""));
    EXPECT_EQ(1, Count(TermID::STRWCHAR));
    EXPECT_EQ("ab", tokens[0]->getText()) << tokens[0]->getText();
}

TEST_F(Lexer, PrefixedRawStrings) {
    ASSERT_EQ(1, TokenParse("u8R\"(ab)\""));
    EXPECT_EQ(1, Count(TermID::STRCHAR8));
    EXPECT_EQ("ab", tokens[0]->getText()) << tokens[0]->getText();

    ASSERT_EQ(1, TokenParse("uR\"(ab)\""));
    EXPECT_EQ(1, Count(TermID::STRCHAR16));
    EXPECT_EQ("ab", tokens[0]->getText()) << tokens[0]->getText();

    ASSERT_EQ(1, TokenParse("UR\"(ab)\""));
    EXPECT_EQ(1, Count(TermID::STRCHAR32));
    EXPECT_EQ("ab", tokens[0]->getText()) << tokens[0]->getText();

    ASSERT_EQ(1, TokenParse("LR\"(ab)\""));
    EXPECT_EQ(1, Count(TermID::STRWCHAR));
    EXPECT_EQ("ab", tokens[0]->getText()) << tokens[0]->getText();
}

TEST_F(Lexer, AdjacentStringLiterals) {
    ASSERT_EQ(2, TokenParse("\"a\" \"b\""));
    EXPECT_EQ(2, Count(TermID::STRCHAR));
    EXPECT_EQ("a", tokens[0]->getText());
    EXPECT_EQ("b", tokens[1]->getText());
}

TEST_F(Lexer, Integer) {
    ASSERT_EQ(1, TokenParse("123456"));
    EXPECT_EQ(1, Count(TermID::INTEGER)) << trust::toString(tokens[0]->getTermID());

    EXPECT_EQ("123456", tokens[0]->getText());

    ASSERT_EQ(3, TokenParse("123456 * 123"));
    EXPECT_EQ(1, Count(TermID::STAR)) << Dump();
    EXPECT_EQ(2, Count(TermID::INTEGER)) << Dump();

    EXPECT_EQ("123456", tokens[0]->getText()) << tokens[0]->getText();
    EXPECT_EQ("*", tokens[1]->getText()) << tokens[1]->getText();
    EXPECT_EQ("123", tokens[2]->getText()) << tokens[2]->getText();
}

TEST_F(Lexer, YieldGlyph) {
    // yield: маркер |^| (симметричная форма |^| значение |^|) - цельный токен.
    ASSERT_EQ(1, TokenParse("|^|"));
    EXPECT_EQ(1, Count(TermID::YIELD)) << Dump();
    EXPECT_EQ("|^|", tokens[0]->getText()) << tokens[0]->getText();
}
TEST_F(Lexer, AwaitWhenGlyphs) {
    // await: |*| (один), |**| (ВСЕ), |***| (ХОТЯ БЫ ОДИН) - цельные токены обрамления передач.
    ASSERT_EQ(1, TokenParse("|*|"));
    EXPECT_EQ(1, Count(TermID::AWAIT)) << Dump();
    EXPECT_EQ("|*|", tokens[0]->getText()) << tokens[0]->getText();

    ASSERT_EQ(1, TokenParse("|**|"));
    EXPECT_EQ(1, Count(TermID::WHEN_ALL)) << Dump();
    EXPECT_EQ("|**|", tokens[0]->getText()) << tokens[0]->getText();

    ASSERT_EQ(1, TokenParse("|***|"));
    EXPECT_EQ(1, Count(TermID::WHEN_ANY)) << Dump();
    EXPECT_EQ("|***|", tokens[0]->getText()) << tokens[0]->getText();
}

TEST_F(Lexer, Float) {
    ASSERT_EQ(1, TokenParse("1.e10"));
    EXPECT_EQ(1, Count(TermID::NUMBER));
    EXPECT_EQ("1.e10", tokens[0]->getText());
}

TEST_F(Lexer, Complex0) {
    if (1 != TokenParse("1j")) {
        for (auto elem : tokens) {
            std::cout << trust::toString(elem->m_id) << " " << elem->getText() << "\n";
        }
    }
    ASSERT_EQ(1, tokens.size());
    EXPECT_EQ(1, Count(TermID::COMPLEX)) << trust::toString(tokens[0]->m_id);
    EXPECT_EQ("1j", tokens[0]->getText());

    // Ведущий знак — отдельный унарный MINUS, не часть литерала.
    if (2 != TokenParse("-1i")) {
        for (auto elem : tokens) {
            std::cout << trust::toString(elem->m_id) << " " << elem->getText() << "\n";
        }
    }
    ASSERT_EQ(2, tokens.size());
    EXPECT_EQ(TermID::MINUS, tokens[0]->m_id);
    EXPECT_EQ(1, Count(TermID::COMPLEX)) << trust::toString(tokens[1]->m_id);
    EXPECT_EQ("1i", tokens[1]->getText());

    if (2 != TokenParse("-1j-0.2")) {
        for (auto elem : tokens) {
            std::cout << trust::toString(elem->m_id) << " " << elem->getText() << "\n";
        }
    }
    ASSERT_EQ(2, tokens.size());
    EXPECT_EQ(TermID::MINUS, tokens[0]->m_id);
    EXPECT_EQ(1, Count(TermID::COMPLEX)) << trust::toString(tokens[1]->m_id);
    EXPECT_EQ("1j-0.2", tokens[1]->getText());

    if (1 != TokenParse("1i+2")) {
        for (auto elem : tokens) {
            std::cout << trust::toString(elem->m_id) << " " << elem->getText() << "\n";
        }
    }
    ASSERT_EQ(1, tokens.size());
    EXPECT_EQ(1, Count(TermID::COMPLEX)) << trust::toString(tokens[0]->m_id);
    EXPECT_EQ("1i+2", tokens[0]->getText());

    if (1 != TokenParse("1j+0.2")) {
        for (auto elem : tokens) {
            std::cout << trust::toString(elem->m_id) << " " << elem->getText() << "\n";
        }
    }
    ASSERT_EQ(1, tokens.size());
    EXPECT_EQ(1, Count(TermID::COMPLEX)) << trust::toString(tokens[0]->m_id);
    EXPECT_EQ("1j+0.2", tokens[0]->getText());
}

TEST_F(Lexer, Complex1) {
    if (1 != TokenParse("1.333+0.e10j")) {
        for (auto elem : tokens) {
            std::cout << trust::toString(elem->m_id) << " " << elem->getText() << "\n";
        }
    }
    ASSERT_EQ(1, tokens.size());
    EXPECT_EQ(1, Count(TermID::COMPLEX));
    EXPECT_EQ("1.333+0.e10j", tokens[0]->getText());
}

TEST_F(Lexer, Term) {

    if (1 != TokenParse("$alpha  ")) {
        for (auto elem : tokens) {
            std::cout << trust::toString(elem->m_id) << " " << elem->getText() << "\n";
        }
    }
    ASSERT_EQ(1, tokens.size());
    EXPECT_EQ(1, Count(TermID::LOCAL)) << Dump();
    EXPECT_EQ("$alpha", tokens[0]->getText());

    ASSERT_EQ(2, TokenParse("буквы    ещёЁ_99"));
    EXPECT_EQ(2, Count(TermID::NAME));
    EXPECT_EQ("буквы", tokens[0]->getText());
    EXPECT_EQ("ещёЁ_99", tokens[1]->getText());

    ASSERT_EQ(5, TokenParse("one \\two \\\\two \t $three @four")) << Dump();
    EXPECT_EQ(1, Count(TermID::NAME)) << Dump();
    EXPECT_EQ(1, Count(TermID::LOCAL)) << Dump();
    EXPECT_EQ(1, Count(TermID::MACRO)) << Dump();
    EXPECT_EQ(2, Count(TermID::MODULE)) << Dump();

    EXPECT_EQ("one", tokens[0]->getText()) << tokens[0]->getText();
    EXPECT_EQ("\\two", tokens[1]->getText()) << tokens[1]->getText();
    EXPECT_EQ("\\\\two", tokens[2]->getText()) << tokens[2]->getText();
    EXPECT_EQ("$three", tokens[3]->getText()) << tokens[3]->getText();
    EXPECT_EQ("@four", tokens[4]->getText()) << tokens[4]->getText();
}

TEST_F(Lexer, AssignEq) {
    ASSERT_EQ(3, TokenParse("token=ssssssss"));
    EXPECT_EQ(2, Count(TermID::NAME));
    EXPECT_EQ(1, Count(TermID::EQ));

    EXPECT_EQ("token", tokens[0]->getText()) << tokens[0]->getText();
    EXPECT_EQ("ssssssss", tokens[2]->getText()) << tokens[2]->getText();

    ASSERT_EQ(3, TokenParse("token:=\"ssssssss\""));
    EXPECT_EQ(1, Count(TermID::NAME));
    EXPECT_EQ(1, Count(TermID::CREATE_NAME));
    EXPECT_EQ(1, Count(TermID::STRCHAR));

    EXPECT_EQ("token", tokens[0]->getText()) << tokens[0]->getText();
    EXPECT_EQ("ssssssss", tokens[2]->getText()) << tokens[2]->getText();

    ASSERT_EQ(3, TokenParse("    token   \t  ::=   'ssssssss'       "));
    EXPECT_EQ(1, Count(TermID::NAME));
    EXPECT_EQ(1, Count(TermID::CREATE_TYPE));
    EXPECT_EQ(1, Count(TermID::STRTCHAR));

    EXPECT_EQ("token", tokens[0]->getText()) << tokens[0]->getText();
    EXPECT_EQ("ssssssss", tokens[2]->getText()) << tokens[2]->getText();
}

TEST_F(Lexer, CodeInner) {
    ASSERT_EQ(3, TokenParse("{%if(){%}   {%}else{%}   {%} %}"));
    EXPECT_EQ(3, Count(TermID::EMBED));
    EXPECT_EQ("if(){", tokens[0]->getText()) << tokens[0]->getText();
    EXPECT_EQ("}else{", tokens[1]->getText()) << tokens[1]->getText();
    EXPECT_EQ("} ", tokens[2]->getText()) << tokens[2]->getText();

    ASSERT_EQ(5, TokenParse("{ {%if(){%}   {%}else{%}   {%} %} }"));
    EXPECT_EQ(1, Count(TermID::LBRACE));
    EXPECT_EQ(1, Count(TermID::RBRACE));
    EXPECT_EQ(3, Count(TermID::EMBED));
    EXPECT_EQ("{", tokens[0]->getText()) << tokens[0]->getText();
    EXPECT_EQ("if(){", tokens[1]->getText()) << tokens[1]->getText();
    EXPECT_EQ("}else{", tokens[2]->getText()) << tokens[2]->getText();
    EXPECT_EQ("} ", tokens[3]->getText()) << tokens[3]->getText();
    EXPECT_EQ("}", tokens[4]->getText()) << tokens[4]->getText();
}

TEST_F(Lexer, Code) {
    ASSERT_EQ(2, TokenParse("{            }"));
    EXPECT_EQ(1, Count(TermID::LBRACE));
    EXPECT_EQ(1, Count(TermID::RBRACE));
    EXPECT_EQ("{", tokens[0]->getText()) << tokens[0]->getText();
    EXPECT_EQ("}", tokens[1]->getText()) << tokens[1]->getText();

    ASSERT_EQ(4, TokenParse("{ { } }"));
    EXPECT_EQ(2, Count(TermID::LBRACE));
    EXPECT_EQ(2, Count(TermID::RBRACE));
}

TEST_F(Lexer, CodeSource) {
    ASSERT_EQ(1, TokenParse("{%%}"));
    EXPECT_EQ(1, Count(TermID::EMBED));
    EXPECT_EQ("", tokens[0]->getText()) << tokens[0]->getText();

    ASSERT_EQ(1, TokenParse("{% % %}"));
    ASSERT_EQ(1, Count(TermID::EMBED));
    ASSERT_EQ(" % ", tokens[0]->getText()) << tokens[0]->getText();
}

TEST_F(Lexer, Function) {
    ASSERT_EQ(1, TokenParse("\\name")) << Dump();
    EXPECT_EQ(1, Count(TermID::MODULE)) << toString(tokens[0]->getTermID());
    EXPECT_EQ("\\name", tokens[0]->getText()) << tokens[0]->getText();

    ASSERT_EQ(1, TokenParse("\\\\name"));
    EXPECT_EQ(1, Count(TermID::MODULE)) << toString(tokens[0]->getTermID());
    EXPECT_EQ("\\\\name", tokens[0]->getText()) << tokens[0]->getText();

    ASSERT_EQ(1, TokenParse("$name"));
    EXPECT_EQ(1, Count(TermID::LOCAL)) << toString(tokens[0]->getTermID());
    EXPECT_EQ("$name", tokens[0]->getText()) << tokens[0]->getText();

    ASSERT_EQ(2, TokenParse("%native"));
    EXPECT_EQ(1, Count(TermID::PERCENT)) << toString(tokens[0]->getTermID());
    EXPECT_EQ(1, Count(TermID::NAME)) << toString(tokens[1]->getTermID());
    EXPECT_EQ("%", tokens[0]->getText()) << tokens[0]->getText();
    EXPECT_EQ("native", tokens[1]->getText()) << tokens[1]->getText();

    ASSERT_EQ(1, TokenParse("@name"));
    EXPECT_EQ(1, Count(TermID::MACRO));
    EXPECT_EQ("@name", tokens[0]->getText()) << tokens[0]->getText();

    ASSERT_EQ(1, TokenParse("@функция_alpha_ёЁ"));
    EXPECT_EQ(1, Count(TermID::MACRO));
    EXPECT_EQ("@функция_alpha_ёЁ", tokens[0]->getText()) << tokens[0]->getText();
}

TEST_F(Lexer, Sentence) {
    ASSERT_EQ(2, TokenParse("token."));
    EXPECT_EQ(1, Count(TermID::NAME));
    ASSERT_EQ(2, TokenParse("token;"));
    EXPECT_EQ(1, Count(TermID::NAME));
}

TEST_F(Lexer, Paren) {
    ASSERT_EQ(3, TokenParse("\\name()")) << Dump();
    EXPECT_EQ(1, Count(TermID::MODULE));
    EXPECT_EQ(1, Count(TermID::LPAREN));
    EXPECT_EQ(1, Count(TermID::RPAREN));

    ASSERT_EQ(4, TokenParse("%функция_alpha_ёЁ ()"));
    EXPECT_EQ(1, Count(TermID::NAME));
    EXPECT_EQ(3, Count(TermID::PERCENT) + Count(TermID::LPAREN) + Count(TermID::RPAREN));
}

TEST_F(Lexer, Module) {
    ASSERT_EQ(1, TokenParse("\\name")) << Dump();
    EXPECT_EQ(1, Count(TermID::MODULE));

    ASSERT_EQ(1, TokenParse("\\\\dir\\module"));
    EXPECT_EQ(1, Count(TermID::MODULE));

    ASSERT_EQ(1, TokenParse("\\dir\\dir\\module"));
    EXPECT_EQ(1, Count(TermID::MODULE));

    ASSERT_EQ(3, TokenParse("\\name::var")) << Dump();
    EXPECT_EQ(1, Count(TermID::MODULE));

    ASSERT_EQ(4, TokenParse("\\\\dir\\module::var.filed")) << Dump();
    EXPECT_EQ(1, Count(TermID::MODULE));
    EXPECT_EQ(1, Count(TermID::DOTNAME)); // `.filed` — слитный dot-сигил

    ASSERT_EQ(4, TokenParse("\\dir\\dir\\module::var.filed")) << Dump();
    EXPECT_EQ(1, Count(TermID::MODULE));
    EXPECT_EQ(1, Count(TermID::DOTNAME));
}

TEST_F(Lexer, Arg) {
    ASSERT_EQ(7, TokenParse("term(name=value);"));
    EXPECT_EQ(3, Count(TermID::NAME));
    EXPECT_EQ(4, Count(TermID::LPAREN) + Count(TermID::EQ) + Count(TermID::RPAREN) + Count(TermID::SEMICOLON));
}

TEST_F(Lexer, Args) {
    ASSERT_EQ(11, TokenParse("$0 $1 $22 $333 $4sss $sss1 %| |% $* $^  ")) << Dump();
    EXPECT_EQ(5, Count(TermID::ARGUMENT)) << Dump();
    // `$^` (псевдопеременная «результат последней операции») — НЕ аргумент: лексится как NAME (как `$$`),
    // чтобы доходить до AST типизированным SystemRefExpr (kind LastResultRef), а не IdentName-текст.
    EXPECT_EQ(1, Count(TermID::ARGS)) << Dump();
    EXPECT_EQ(1, Count(TermID::TRANSFER_BEGIN)) << Dump();
    EXPECT_EQ(1, Count(TermID::TRANSFER_END)) << Dump();
    EXPECT_EQ(2, Count(TermID::NAME)) << Dump();
    EXPECT_EQ(1, Count(TermID::LOCAL)) << Dump();
}

TEST_F(Lexer, MutArgs) {
    ASSERT_EQ(11, TokenParse("$0^ $1^ $22 $333 $4sss^ $sss1^ %| |% $* $^  ")) << Dump();
    EXPECT_EQ(5, Count(TermID::ARGUMENT)) << Dump();
    EXPECT_EQ(1, Count(TermID::ARGS)) << Dump();
    EXPECT_EQ(1, Count(TermID::TRANSFER_BEGIN)) << Dump();
    EXPECT_EQ(1, Count(TermID::TRANSFER_END)) << Dump();
    EXPECT_EQ(2, Count(TermID::NAME)) << Dump();
    EXPECT_EQ(1, Count(TermID::LOCAL)) << Dump();
}

/* @{      }@
 * {@      @}
 *
 * SyncNone
 * SyncTimedMutex
 * SyncTimedShared
 * SyncSingleThread
 *
 * [@ unused @]
 * [@ unsafe(on) @]
 * [@ warning(no=100, message="ddddddddd") @]
 *
 * {@ func.unused ::=  1 @};  # &*
 *
 */
TEST_F(Lexer, UTF8) {
    ASSERT_EQ(7, TokenParse("термин(имя=значение);"));
    EXPECT_EQ(3, Count(TermID::NAME)) << Dump();
    EXPECT_EQ(4, Count(TermID::LPAREN) + Count(TermID::EQ) + Count(TermID::RPAREN) + Count(TermID::SEMICOLON)) << Dump();
}

TEST_F(Lexer, MutUTF8) {
    ASSERT_EQ(7, TokenParse("термин^(имя^=значение);"));
    EXPECT_EQ(3, Count(TermID::NAME)) << Dump();
    EXPECT_EQ(4, Count(TermID::LPAREN) + Count(TermID::EQ) + Count(TermID::RPAREN) + Count(TermID::SEMICOLON)) << Dump();
    ASSERT_EQ(7, TokenParse("термин^(имя^=значение);"));
    EXPECT_EQ(3, Count(TermID::NAME)) << Dump();
    EXPECT_EQ(4, Count(TermID::LPAREN) + Count(TermID::EQ) + Count(TermID::RPAREN) + Count(TermID::SEMICOLON)) << Dump();
}

TEST_F(Lexer, ELLIPSIS) {
    ASSERT_EQ(2, TokenParse("... ...")) << Dump();
    EXPECT_EQ(2, Count(TermID::ELLIPSIS)) << Dump();
}

TEST_F(Lexer, Alias) {
    ASSERT_EQ(5, TokenParse("+>:<-")) << Dump();
    EXPECT_EQ(5, Count(TermID::PLUS) + Count(TermID::GT) + Count(TermID::COLON) + Count(TermID::LT) + Count(TermID::MINUS)) << Dump();

    ASSERT_EQ(4, TokenParse("@alias := @ALIAS;")) << Dump();
    EXPECT_EQ(2, Count(TermID::MACRO)) << Dump();

    ASSERT_EQ(7, TokenParse("/** Comment */@@   alias2   @@      ALIAS2 @@@@##< Комментарий")) << Dump();
    EXPECT_EQ(2, Count(TermID::DOCUMENT));
    EXPECT_EQ(2, Count(TermID::NAME));
    EXPECT_FALSE(tokens[0]->m_mapperRange.begin.isInvalid()) << Dump();
    EXPECT_FALSE(tokens[1]->m_mapperRange.begin.isInvalid()) << Dump();

    ASSERT_EQ(2, TokenParse("/** Русские символы */name")) << Dump();
    EXPECT_EQ(1, Count(TermID::DOCUMENT));
    EXPECT_EQ(1, Count(TermID::NAME));
    EXPECT_FALSE(tokens[0]->m_mapperRange.begin.isInvalid());
    EXPECT_FALSE(tokens[1]->m_mapperRange.begin.isInvalid());
}

TEST_F(Lexer, TrailingBlockDoc) {
    ASSERT_EQ(3, TokenParse("/**< first */ /**< second */ x")) << Dump();
    EXPECT_EQ(2, Count(TermID::DOCUMENT)) << Dump();
    EXPECT_EQ(1, Count(TermID::NAME)) << Dump();
    EXPECT_TRUE(tokens[0]->getText().starts_with("/**<")) << Dump();
    EXPECT_TRUE(tokens[1]->getText().starts_with("/**<")) << Dump();
}

TEST_F(Lexer, SlashDocComments) {
    // `///` — ведущий, `///<` — хвостовой документирующий комментарий (C++-запись).
    ASSERT_EQ(2, TokenParse("/// lead\nname")) << Dump();
    EXPECT_EQ(1, Count(TermID::DOCUMENT)) << Dump();
    EXPECT_EQ(1, Count(TermID::NAME)) << Dump();
    EXPECT_EQ("/// lead", std::string(tokens[0]->getText())) << Dump();
    EXPECT_EQ(trust::parser::token_type::DOCUMENT, tokens[0]->m_lexer_type) << Dump();

    ASSERT_EQ(2, TokenParse("name ///< trail")) << Dump();
    EXPECT_EQ(1, Count(TermID::DOCUMENT)) << Dump();
    EXPECT_EQ("///< trail", std::string(tokens[1]->getText())) << Dump();
    EXPECT_EQ(trust::parser::token_type::DOCUMENT_INLINE, tokens[1]->m_lexer_type) << Dump();
}

TEST_F(Lexer, DoubleSlashRemainsDivision) {
    // `//` — целочисленное деление, не комментарий; `//=` — составное присваивание.
    ASSERT_EQ(3, TokenParse("a // b")) << Dump();
    EXPECT_EQ(1, Count(TermID::OPERATOR_DIV)) << Dump();
    EXPECT_EQ(0, Count(TermID::DOCUMENT)) << Dump();

    ASSERT_EQ(3, TokenParse("a //= b")) << Dump();
    EXPECT_EQ(1, Count(TermID::OP_ASSIGN)) << Dump();
}

// --- Перенос длинных литералов '\' + перевод строки (склейка строк) ---

TEST_F(Lexer, PlainIntegerNoContinuationNoWarning) {
    ctx.diag().clear();
    ASSERT_EQ(1, TokenParse("12345")) << Dump();
    EXPECT_EQ(1, Count(TermID::INTEGER)) << Dump();
    EXPECT_EQ("12345", tokens[0]->getText());
    EXPECT_EQ(0, ctx.diag().errorCount());
    EXPECT_EQ(0, ctx.diag().warningCount());
}

TEST_F(Lexer, ContinuationLongInteger) {
    ctx.diag().clear();
    ASSERT_EQ(1, TokenParse("12345678901\\\n2345")) << Dump();
    EXPECT_EQ(1, Count(TermID::INTEGER)) << Dump();
    EXPECT_EQ("123456789012345", tokens[0]->getText()) << tokens[0]->getText();
    EXPECT_EQ(0, ctx.diag().errorCount());
    EXPECT_EQ(0, ctx.diag().warningCount()); // 15 цифр >= 9 - без предупреждения
}

TEST_F(Lexer, ContinuationShortIntegerWarns) {
    ctx.diag().clear();
    ASSERT_EQ(1, TokenParse("123\\\n45")) << Dump();
    EXPECT_EQ(1, Count(TermID::INTEGER)) << Dump();
    EXPECT_EQ("12345", tokens[0]->getText()) << tokens[0]->getText();
    EXPECT_EQ(0, ctx.diag().errorCount());
    EXPECT_EQ(1, ctx.diag().warningCount()); // 5 цифр < 9 - предупреждение
}

TEST_F(Lexer, ContinuationRationalNumerator) {
    ctx.diag().clear();
    ASSERT_EQ(1, TokenParse("12345\\\n67890\\7")) << Dump();
    EXPECT_EQ(1, Count(TermID::RATIONAL)) << Dump();
    EXPECT_EQ("1234567890\\7", tokens[0]->getText()) << tokens[0]->getText();
    EXPECT_EQ(0, ctx.diag().errorCount());
    EXPECT_EQ(0, ctx.diag().warningCount()); // 11 цифр >= 9
}

TEST_F(Lexer, ContinuationRationalDenominator) {
    ctx.diag().clear();
    ASSERT_EQ(1, TokenParse("5\\1234567890\\\n1")) << Dump();
    EXPECT_EQ(1, Count(TermID::RATIONAL)) << Dump();
    EXPECT_EQ("5\\12345678901", tokens[0]->getText()) << tokens[0]->getText();
    EXPECT_EQ(0, ctx.diag().errorCount());
    EXPECT_EQ(0, ctx.diag().warningCount()); // 12 цифр >= 9
}

TEST_F(Lexer, ContinuationShortRationalWarns) {
    ctx.diag().clear();
    ASSERT_EQ(1, TokenParse("12\\\n3\\4")) << Dump();
    EXPECT_EQ(1, Count(TermID::RATIONAL)) << Dump();
    EXPECT_EQ("123\\4", tokens[0]->getText()) << tokens[0]->getText();
    EXPECT_EQ(0, ctx.diag().errorCount());
    EXPECT_EQ(1, ctx.diag().warningCount()); // 4 цифры < 9 - предупреждение
}

TEST_F(Lexer, ContinuationStrChar) {
    ctx.diag().clear();
    ASSERT_EQ(1, TokenParse("\"ab\\\ncd\"")) << Dump();
    EXPECT_EQ(1, Count(TermID::STRCHAR)) << Dump();
    EXPECT_EQ("abcd", tokens[0]->getText()) << tokens[0]->getText();
    EXPECT_EQ(0, ctx.diag().errorCount());
    EXPECT_EQ(0, ctx.diag().warningCount());
}

TEST_F(Lexer, ContinuationStrWChar) {
    ctx.diag().clear();
    ASSERT_EQ(1, TokenParse("'ab\\\ncd'")) << Dump();
    EXPECT_EQ(1, Count(TermID::STRTCHAR)) << Dump();
    EXPECT_EQ("abcd", tokens[0]->getText()) << tokens[0]->getText();
    EXPECT_EQ(0, ctx.diag().errorCount());
    EXPECT_EQ(0, ctx.diag().warningCount());
}

TEST_F(Lexer, ContinuationSpaceBetweenErrorStrChar) {
    ctx.diag().clear();
    TokenParse("\"ab\\ \ncd\"");
    EXPECT_GT(ctx.diag().errorCount(), 0) << "whitespace between '\\' and newline inside a string must be a lexer error";
}

TEST_F(Lexer, ContinuationSpaceBetweenErrorInteger) {
    ctx.diag().clear();
    TokenParse("12\\ \n3");
    EXPECT_GT(ctx.diag().errorCount(), 0) << "whitespace between '\\' and newline after an integer must be a lexer error";
}

// --- Лексические границы (longest-match) ---
// Эти сочетания синтаксически НЕ являются валидными операторами программы, поэтому проверяются на
// уровне сканера (raw-текст), а не через `--emit-lexemes` (тому нужен разбираемый источник).

TEST_F(Lexer, DecDoesNotMergeIntoFollow) {
    ASSERT_EQ(3, TokenParse("a--b")) << Dump();
    EXPECT_EQ(TermID::NAME, tokens[0]->getTermID()) << Dump();
    EXPECT_EQ(TermID::OP_DEC, tokens[1]->getTermID()) << Dump();
    EXPECT_EQ(TermID::NAME, tokens[2]->getTermID()) << Dump();
}

TEST_F(Lexer, FollowIsSingleToken) {
    ASSERT_EQ(3, TokenParse("a-->b")) << Dump();
    EXPECT_EQ(TermID::NAME, tokens[0]->getTermID()) << Dump();
    EXPECT_EQ(TermID::FOLLOW, tokens[1]->getTermID()) << Dump();
    EXPECT_EQ(TermID::NAME, tokens[2]->getTermID()) << Dump();
}

TEST_F(Lexer, AliasMinusIsSingleToken) {
    ASSERT_EQ(3, TokenParse("a:-1")) << Dump();
    EXPECT_EQ(TermID::NAME, tokens[0]->getTermID()) << Dump();
    EXPECT_EQ(TermID::ALIAS_NAME, tokens[1]->getTermID()) << Dump();
    EXPECT_EQ(TermID::INTEGER, tokens[2]->getTermID()) << Dump();
}

TEST_F(Lexer, RangeIsTwoDots) {
    ASSERT_EQ(3, TokenParse("1..5")) << Dump();
    EXPECT_EQ(TermID::INTEGER, tokens[0]->getTermID()) << Dump();
    EXPECT_EQ(TermID::RANGE, tokens[1]->getTermID()) << Dump();
    EXPECT_EQ(TermID::INTEGER, tokens[2]->getTermID()) << Dump();
}

TEST_F(Lexer, EllipsisIsThreeDots) {
    ASSERT_EQ(3, TokenParse("1...5")) << Dump();
    EXPECT_EQ(TermID::INTEGER, tokens[0]->getTermID()) << Dump();
    EXPECT_EQ(TermID::ELLIPSIS, tokens[1]->getTermID()) << Dump();
    EXPECT_EQ(TermID::INTEGER, tokens[2]->getTermID()) << Dump();
}
