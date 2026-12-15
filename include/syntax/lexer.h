#pragma once

#include "syntax/term/term.h"
#include "syntax/parser.h"

#include "syntax/parser_services.hpp"
#include "syntax/util/diag.hpp"

#include <string>
#include <type_traits>
#include <unordered_set>

// #define YY_FATAL_ERROR(msg) trust::Scanner::FatalError(msg, lineno(), yyleng, *source_string)
//  Flex expects the signature of yylex to be defined in the macro YY_DECL, and
//  the C++ parser expects it to be declared. We can factor both as follows.

#define YY_DECL trust::parser::token_type trust::Scanner::lex(TermPtr* yylval)

#ifndef __FLEX_LEXER_H
#define yyFlexLexer TrustFlexLexer
#include "FlexLexer.h"
#undef yyFlexLexer
#endif // __FLEX_LEXER_H

namespace trust {

/** Scanner is a derived class to add some extra function to the scanner
 * class. Flex itself creates a class named yyFlexLexer, which is renamed using
 * macros to ExampleFlexLexer. However we change the context of the generated
 * yylex() function to be contained within the Scanner class. This is required
 * because the yylex() defined in ExampleFlexLexer has no parameters. */
class Scanner : public TrustFlexLexer {
  public:
    /** Create a new scanner object. Uses Context and SourceMapper to read input. */
    Scanner(trust::ParserServices ctx, trust::MapperFile src, std::size_t skipPrefix = 0);

    template <class Ctx>
        requires(!std::is_same_v<std::remove_cvref_t<Ctx>, trust::ParserServices>)
    Scanner(Ctx& ctx, trust::MapperFile src, std::size_t skipPrefix = 0)
    : Scanner(trust::makeParserServices(ctx), src, skipPrefix) {}

    /** Required for virtual functions */
    virtual ~Scanner();

    /** Минимальное число десятичных цифр литерала, начиная с которого перенос длинного
     *  целого/рационала символом '\\' в конце строки считается оправданным (без
     *  предупреждения). При переносе литерала с меньшим числом цифр выдаётся Warning. */
    static constexpr int kMinContinuedDigits = 9;

    trust::ParserServices m_ctx;
    trust::MapperFile m_srcIdx;
    int m_offset;

    /** Абсолютная позиция в исходном тексте (поддерживается YY_USER_ACTION) */
    int m_current_pos{0};

    /** Вычисляет смещение начала текущего токена в исходном коде */
    int tokenStartOffset() const { return m_current_pos - yyleng; }

    /** Диапазон формируемого сейчас токена (1-based, для source-map/diag).
     *  len < 0 → весь токен (yyleng). Единственное место конверсии offset→range в лексере. */
    trust::MapperRange currentTokenRange(int len = -1) const {
        const int start = tokenStartOffset(); // 0-based начало токена
        const int end = (len < 0) ? tokenStartOffset() + yyleng : tokenStartOffset() + len;
        return trust::MapperRange(m_srcIdx, start + 1, end + 1);
    }

    /** Возвращает текст текущего токена (или его фрагмент со смещением skip и длиной len).
     *  Значение len < 0 означает «весь оставшийся текст токена после skip». */
    std::string_view tokenText(size_t skip = 0, int len = -1) const {
        auto src = m_ctx.source().source(m_srcIdx);
        size_t start = static_cast<size_t>(m_current_pos - yyleng) + skip;
        size_t length = len < 0 ? static_cast<size_t>(yyleng) - skip : static_cast<size_t>(len);
        return std::string_view(src.data() + start, length);
    }

    /** Позиция начала содержимого для состояний, где накапливается буфер */
    int m_content_begin{0};

    /** Длина накопленного содержимого (от m_content_begin до текущей позиции).
     *  includeClose=true — включает только что распознанный закрывающий маркер (док-комментарий),
     *  false — исключает его (строки, {% %}, `символ`, текст макроса). */
    int contentLength(bool includeClose) const { return m_current_pos - m_content_begin - (includeClose ? 0 : yyleng); }

    /** Открывающая кавычка текущего строкового литерала (`"` — STRCHAR, `'` — STRTCHAR).
     *  Одно состояние state_STRING обслуживает все виды; вид терма/токена — в m_string_term/m_string_token. */
    char m_string_quote{'"'};
    TermID m_string_term{TermID::STRCHAR};
    parser::token_type m_string_token{parser::token_type::STRCHAR};

    /** Закрывающий разделитель raw string в формате ')' + разделитель + кавычка.
     *  Для R"foo(...)foo" хранит ")foo\"" (3 символа). */
    std::string m_raw_closing;

    /** Вид терма/токена текущего raw-литерала: семейство задаёт префикс (u8/u/U/L), для
     *  неперефиксного R"…" — StrChar, R'…' — StrWChar. */
    TermID m_raw_term{TermID::STRCHAR};
    parser::token_type m_raw_token{parser::token_type::STRCHAR};

    size_t m_macro_count;
    size_t m_macro_del;
    TermPtr m_macro_body;

    /// true, когда лексер находится ВНУТРИ `@@ ... @@` (имя или тело макроса, между парой `@@`).
    /// Отдельный от m_macro_count флаг: m_macro_count мутирует и парсер (GetNextToken),
    /// поэтому его паритет ненадёжен для определения «внутри макроса». Тумблится в правиле `@@`.
    bool m_inMacroSeq{false};

    /// Глубина вложенности атрибутов `@[...@]`. `]` на нулевой глубине скобок внутри атрибута
    /// закрывает атрибут (ATTR_COMPLETE), поэтому `m_in_attr` парсера сбрасывается и макросы
    /// после закрытия раскрываются. Каноническое `@]` сохранено (меняются только эти счётчики).
    int m_attr_depth{0};
    /// Глубина `[`/`]` ВНУТРИ текущего атрибута: закрывающий `]` относится к атрибуту только
    /// при нулевой глубине (иначе это закрытие вложенного массива/индекса в параметрах).
    int m_attr_bracket_depth{0};

    /// Диагностика неканонического закрытия атрибута `]` (без '@'): severity -Wsigil,
    /// fixit заменяет `]` на `@]`. Каноническое `@]` не диагностируется.
    void reportAttrClosingSigil();

    /// Диагностика `-Wmixed-encoding`: identifier-токен содержит и ASCII-букву, и не-ASCII (UTF-8)
    /// символ (в одном имени смешаны разные кодировки). Дедуп — по имени в пределах файла.
    void checkMixedEncodingIdentifier();

    /// Уже выданные `-Wmixed-encoding` имена (дедуп в пределах файла).
    std::unordered_set<std::string> m_mixedReported;

    static SequenceType ParseLexem(trust::ParserServices ctx, const std::string str);

    template <class Ctx>
        requires(!std::is_same_v<std::remove_cvref_t<Ctx>, trust::ParserServices>)
    static SequenceType ParseLexem(Ctx& ctx, const std::string str) {
        return ParseLexem(trust::makeParserServices(ctx), str);
    }

    std::vector<TermID> m_braceStack;

    void braceMismatchError(TermID expected, TermID got);

    void checkBraceClose(TermID expected) {
        if (m_braceStack.empty()) {
            braceMismatchError(expected, TermID::END);
            return;
        }
        TermID top = m_braceStack.back();
        if (top != expected) {
            braceMismatchError(expected, top);
            return;
        }
        m_braceStack.pop_back();
    }

    /** This is the main lexing function. It is generated by flex according to
     * the macro declaration YY_DECL above. The generated bison parser then
     * calls this virtual function to fetch new tokens. */
    virtual parser::token_type lex(TermPtr* yylval);

    // -- Действия маркеров обрамления макросов. Вызываются напрямую из правил сырых
    //    маркеров `@@`/`@@@`/`@@@@`, а также из Parser::GetNextToken для маркерных
    //    макросов (имя с телом-лексемой @\@@/@\@@@/@\@@@@), привязанных к токену.
    //    Меняют состояние лексера (m_macro_count/m_macro_del/m_inMacroSeq, вход в
    //    state_MACRO_STR) и, если нужно, эмитят маркерный токен в `out`.
    //    Возвращают true, если токен сформирован (его надо вернуть из lex()),
    //    и false, если токен не нужен (например, вход в текстовое тело - лексер продолжает).
    bool macroSeqAction(TermPtr& out); // @@ : open (count 0->1) | name-close/seq-open (count 1->2) -> MACRO_SEQ
    bool macroStrAction(TermPtr& out); // @@@ : text-open (count 1) -> вход в MACRO_STR (токен не эмитится)
    bool macroDelAction(TermPtr& out); // @@@@ : del (count 1->0) | seq-terminator (count 2->0) -> MACRO_DEL
    // Вход в flex-состояние state_MACRO_STR. Определён в lexer.l (flex-специфично: константа
    // state_MACRO_STR видна только внутри сгенерированного сканера, дублировать её нельзя).
    void enterMacroStr();

    /// Диагностика лексера по id владельца (текст сообщения — в таблице `syntax/util/diag.hpp`).
    void reportLexerError(trust::syntax::ErrorId id, const trust::MapperRange& range);
    /// Диагностика лексера с вариативным сообщением (подставляется в `{}`-сообщение `LexerError`).
    void reportLexerError(trust::syntax::ErrorId id, const trust::MapperRange& range, std::string_view message);

    void LexerError(const char* msg) override {
        // ВАЖНО: позиция должна указывать на ТЕКУЩИЙ токен (currentTokenRange), а не на
        // m_offset - курсор заполнения буфера flex (число скормленных байт = конец файла).
        // Иначе ЛЮБАЯ ошибка лексера ("Unexpected character", "Unterminated string", ...)
        // рисовалась бы на последнем символе файла.
        reportLexerError(trust::syntax::ErrorId::LexerError, currentTokenRange(), msg);
    }

    // Override Flex C++ scanner input to read from SourceMapper
    int LexerInput(char* buf, int max_size) override;

    // -- Литералы с переносом строк '\'+перевод строки (склейка). Реализованы в
    //    src/syntax/lexer/lexer.cpp, вызываются из правил flex (lexer.l). Убирают из текста
    //    склейки '\'+перевод строки; если склеек нет - терм остаётся view в исходник.
    //    buildNumberTerm дополнительно выдаёт Warning при переносе литерала с числом
    //    цифр меньше kMinContinuedDigits.
    TermPtr buildStringLiteralTerm(TermID id, parser::token_type tok, const char* text, int len);
    /// Raw-литерал: тело нормализуется в escaped-spelling (как обычные строки), чтобы кодоген имел
    /// единый путь эмиссии C++-литерала и raw-семантика (backslash — литеральный символ) сохранялась.
    TermPtr buildRawStringLiteralTerm(TermID id, parser::token_type tok, const char* text, int len);
    TermPtr buildNumberTerm(TermID id, parser::token_type tok, const char* text, int len);
};

} // namespace trust
