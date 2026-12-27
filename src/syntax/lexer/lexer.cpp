#include "syntax/lexer.h"

#include "syntax/util/diag.hpp"
#include "syntax/util/sigil_option.hpp"
#include "diag/base_diags.hpp"
#include "utils/error.hpp"
#include "utils/strings/strings_escape.hpp"

#include <optional>
#include <string>

namespace trust {

void Scanner::reportLexerError(trust::syntax::ErrorId id, const trust::MapperRange& range) {
    m_ctx.diag().reportError(id, range);
}

void Scanner::reportLexerError(trust::syntax::ErrorId id, const trust::MapperRange& range, std::string_view message) {
    EXPECT(!message.empty() && "reportLexerError: message is required for a variadic diagnostic");
    m_ctx.diag().reportError(id, range, std::string(message));
}

Scanner::Scanner(trust::ParserServices ctx, trust::MapperFile src, std::size_t skipPrefix)
: TrustFlexLexer(nullptr, &std::cout)
, m_ctx(ctx)
, m_srcIdx(src)
, m_offset(static_cast<int>(skipPrefix))
, m_current_pos(static_cast<int>(skipPrefix))
, m_macro_count(0)
, m_macro_del(0) {
}

void Scanner::checkMixedEncodingIdentifier() {
    // Триггер — смешение КОДИРОВОК в одном имени: ASCII-буква И не-ASCII (UTF-8) символ.
    // Такое имя кодируется `u_`-hex-схемой (не `ru_`); предупреждение помогает заметить опечатку.
    const std::string_view text = tokenText();
    bool hasAsciiLetter = false;
    bool hasNonAscii = false;
    for (const char ch : text) {
        const auto b = static_cast<unsigned char>(ch);
        if (b < 0x80) {
            if ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z')) {
                hasAsciiLetter = true;
            }
        } else {
            hasNonAscii = true;
        }
    }
    if (!hasAsciiLetter || !hasNonAscii) {
        return;
    }
    if (!m_mixedReported.emplace(text).second) {
        return; // одно предупреждение на имя в пределах файла
    }
    m_ctx.report(currentTokenRange(), syntax::DiagId::MixedEncoding, "identifier '{}' mixes ASCII and non-ASCII characters", text);
}

Scanner::~Scanner() {
}

void Scanner::reportAttrClosingSigil() {
    const std::optional<Severity> kSeverity = sigilSeverity(m_ctx.opts());
    if (!kSeverity.has_value()) {
        return;
    }
    const MapperRange range = currentTokenRange();
    auto* entry = m_ctx.diag().report(*kSeverity, range, diag::DiagId::NoSigil, "attribute closing ']' is missing '@' sigil");
    if (entry != nullptr && !range.isInvalid()) {
        m_ctx.diag().fixit(entry, range, "@]");
    }
}

bool Scanner::macroSeqAction(TermPtr& out) {
    if (m_macro_count == 0) {
        m_macro_count = 1;
        m_inMacroSeq = true;
    } else if (m_macro_count == 1) {
        m_macro_count = 2;
    } else {
        LexerError("Nested '@@' inside macro seq body is not allowed");
        return false;
    }
    out = Term::Create(TermID::MACRO_SEQ, parser::token_type::MACRO_SEQ, "@@", 2, currentTokenRange(yyleng));
    return true;
}

bool Scanner::macroStrAction(TermPtr& out) {
    if (m_macro_count == 1) {
        // Открытие текстового тела: вход в state_MACRO_STR, токен не эмитится
        // (лексер продолжает сканирование внутри текстового тела).
        enterMacroStr();
        m_content_begin = m_current_pos;
        return false;
    }
    if (m_macro_count == 2) {
        LexerError("'@@@' inside macro seq body is not allowed: use '@@@@' to close the macro");
        return false;
    }
    LexerError("'@@@' is not allowed outside a macro definition");
    return false;
}

bool Scanner::macroDelAction(TermPtr& out) {
    if (m_macro_count == 1) {
        // Удаление макроса: `@@ имя @@@@`.
        m_macro_count = 0;
        m_inMacroSeq = false;
        out = Term::Create(TermID::MACRO_DEL, parser::token_type::MACRO_DEL, "@@@@", 4, currentTokenRange(yyleng));
        return true;
    }
    if (m_macro_count == 2) {
        // Универсальный терминатор `@@@@`: конец seq-тела.
        m_macro_count = 0;
        m_inMacroSeq = false;
        out = Term::Create(TermID::MACRO_DEL, parser::token_type::MACRO_DEL, "@@@@", 4, currentTokenRange(yyleng));
        return true;
    }
    LexerError("'@@@@' is not allowed outside a macro definition");
    return false;
}

int Scanner::LexerInput(char* buf, int max_size) {
    auto source = m_ctx.source().source(m_srcIdx);
    if (m_offset >= static_cast<int>(source.size())) {
        return 0;
    }
    int n = std::min(max_size, static_cast<int>(source.size()) - m_offset);
    std::memcpy(buf, source.data() + m_offset, n);
    m_offset += n;
    return n;
}

namespace {
// Склейка строк в длинных литералах: обратный слэш '\' в самом конце физической строки,
// непосредственно перед переводом строки (LF или CRLF). Сам '\' и перевод строки
// удаляются, содержимое следующей строки продолжает текущий литерал. Пробелы между '\'
// и переводом строки недопустимы (обрабатывается правилами flex).

bool HasLineContinuation(const char* s, int n) {
    for (int i = 0; i + 1 < n; ++i) {
        if (s[i] == '\\') {
            if (s[i + 1] == '\n') {
                return true;
            }
            if (s[i + 1] == '\r' && i + 2 < n && s[i + 2] == '\n') {
                return true;
            }
        }
    }
    return false;
}

std::string StripLineContinuations(const char* s, int n) {
    std::string out;
    out.reserve(static_cast<size_t>(n));
    for (int i = 0; i < n; ++i) {
        if (s[i] == '\\' && i + 1 < n && s[i + 1] == '\n') {
            ++i;
            continue;
        }
        if (s[i] == '\\' && i + 2 < n && s[i + 1] == '\r' && s[i + 2] == '\n') {
            i += 2;
            continue;
        }
        out.push_back(s[i]);
    }
    return out;
}

int CountDecimalDigits(const std::string& s) {
    int c = 0;
    for (char ch : s) {
        if (ch >= '0' && ch <= '9') {
            ++c;
        }
    }
    return c;
}
} // namespace

TermPtr Scanner::buildStringLiteralTerm(TermID id, parser::token_type tok, const char* text, int len) {
    auto src = m_ctx.source().source(m_srcIdx);
    const int idx = static_cast<int>(text - src.data());
    trust::MapperRange rng(m_srcIdx, idx + 1, idx + len + 1);
    // Валидация escape-последовательностей (единый разбор `parseCppStringEscape`): неизвестная
    // или оборванная последовательность и недопустимая кодовая точка — ошибка лексера с локацией.
    const std::string_view body(text, static_cast<std::size_t>(len));
    for (std::size_t i = 0; i < body.size(); ++i) {
        if (body[i] != '\\') {
            continue;
        }
        if (i + 1 < body.size() && body[i + 1] == '\n') {
            ++i; // line continuation LF
            continue;
        }
        if (i + 2 < body.size() && body[i + 1] == '\r' && body[i + 2] == '\n') {
            i += 2; // line continuation CRLF
            continue;
        }
        const std::optional<utils::CppStringEscape> esc = utils::parseCppStringEscape(body, i);
        if (!esc.has_value()) {
            const std::size_t escLen = (i + 1 < body.size()) ? 2 : 1;
            const trust::MapperRange escRange(m_srcIdx, idx + 1 + static_cast<int>(i), idx + 1 + static_cast<int>(i + escLen));
            m_ctx.diag().reportError(trust::syntax::ErrorId::LexerError, escRange,
                                     std::string("invalid escape sequence in string literal: '") + std::string(body.substr(i, escLen)) + "'");
            ++i;
            continue;
        }
        if (esc->kind == utils::CppStringEscape::Kind::kCodePoint && (esc->value > 0x10FFFF || (esc->value >= 0xD800 && esc->value <= 0xDFFF))) {
            const trust::MapperRange escRange(m_srcIdx, idx + 1 + static_cast<int>(i), idx + 1 + static_cast<int>(esc->next));
            reportLexerError(trust::syntax::ErrorId::LexerError, escRange, "invalid Unicode code point in escape sequence");
        }
        i = esc->next - 1;
    }
    if (!HasLineContinuation(text, len)) {
        // без склеек - терм view в исходник (без копии, round-trip не меняется)
        return Term::Create(id, tok, text, static_cast<size_t>(len), rng);
    }
    // со склейками - собираем однострочное содержимое без маркеров '\'+перевод строки
    return Term::Create(id, StripLineContinuations(text, len), rng, tok);
}
namespace {

/// Тело raw-литерала -> escaped-spelling (домен текста обычных строк: `\n`, `\\`, `\"`, octal).
/// Raw-строка содержит backslash как литеральный символ; downstream-кодоген копирует escape-пары
/// как есть, поэтому нормализация выполняется ОДИН раз на границе lexer'а.
std::string rawBodyToEscapedSpelling(const char* text, int len) {
    std::string out;
    out.reserve(static_cast<std::size_t>(len));
    for (int i = 0; i < len; ++i) {
        const auto c = static_cast<unsigned char>(text[i]);
        switch (c) {
        case '\\':
            out += "\\\\";
            break;
        case '"':
            out += "\\\"";
            break;
        case '\n':
            out += "\\n";
            break;
        case '\r':
            out += "\\r";
            break;
        case '\t':
            out += "\\t";
            break;
        default:
            if (c < 0x20 || c == 0x7F) {
                out += '\\';
                out += static_cast<char>('0' + ((c >> 6) & 0x07));
                out += static_cast<char>('0' + ((c >> 3) & 0x07));
                out += static_cast<char>('0' + (c & 0x07));
            } else {
                out += static_cast<char>(c);
            }
            break;
        }
    }
    return out;
}

} // namespace

TermPtr Scanner::buildRawStringLiteralTerm(TermID id, parser::token_type tok, const char* text, int len) {
    auto src = m_ctx.source().source(m_srcIdx);
    const int idx = static_cast<int>(text - src.data());
    trust::MapperRange rng(m_srcIdx, idx + 1, idx + len + 1);
    return Term::Create(id, rawBodyToEscapedSpelling(text, len), rng, tok);
}

TermPtr Scanner::buildNumberTerm(TermID id, parser::token_type tok, const char* /*yytext*/, int len) {
    // ВАЖНО: view-терм обязан указывать на ПЕРСИСТЕНТНЫЙ исходный текст (SourceMapper),
    // а не на временный буфер flex (yytext). Длина совпадения len == yyleng.
    auto src = m_ctx.source().source(m_srcIdx);
    const char* text = src.data() + tokenStartOffset();
    trust::MapperRange rng = currentTokenRange(len);
    if (!HasLineContinuation(text, len)) {
        // без склеек - терм view в исходник
        return Term::Create(id, tok, text, static_cast<size_t>(len), rng);
    }
    std::string cleaned = StripLineContinuations(text, len);
    const int digits = CountDecimalDigits(cleaned);
    if (digits < kMinContinuedDigits) {
        m_ctx.diag().report(Severity::Warning, rng, syntax::DiagId::LineContinuedNumber,
                            "Numeric literal is split across lines but has only {} digit(s); line continuation is meant for numbers with at least {} digits.",
                            digits, kMinContinuedDigits);
    }
    return Term::Create(id, std::move(cleaned), rng, tok);
}

void Scanner::braceMismatchError(TermID expected, TermID got) {
    std::string msg = std::string("Brace mismatch: expected '") + trust::toString(expected) + "' but got '" + trust::toString(got) +
                      "' (stack depth: " + std::to_string(m_braceStack.size()) + ")";
    auto loc = trust::MapperLocation::makeLoc(m_srcIdx, static_cast<size_t>(std::max(1, m_current_pos + 1)));
    m_ctx.diag().reportError(trust::syntax::ErrorId::BraceMismatch, trust::MapperRange(loc, loc), msg);
}

SequenceType Scanner::ParseLexem(trust::ParserServices ctx, const std::string str) {
    SequenceType result;
    trust::MapperFile src = ctx.source().addSource("parselexem", str);
    Scanner lexer(ctx, src);

    TermPtr tok;
    while (lexer.lex(&tok) != parser::token::END) {
        result.push_back(tok);
    }
    return result;
}

} // namespace trust

#ifdef yylex
#undef yylex
#endif

int TrustFlexLexer::yylex() {
    return 0;
}

/* When the scanner receives an end-of-file indication from YY_INPUT, it then
 * checks the yywrap() function. If yywrap() returns false (zero), then it is
 * assumed that the function has gone ahead and set up `yyin' to point to
 * another input file, and scanning continues. If it returns true (non-zero),
 * then the scanner terminates, returning 0 to its caller. */

int TrustFlexLexer::yywrap() {
    return 1;
}