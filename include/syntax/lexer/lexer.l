/*** Flex Declarations and Options ***/


/* enable c++ scanner class generation */
%option c++

%option 8bit

/* change the name of the scanner class. results in "ExampleFlexLexer" */
%option prefix="Trust"

/* the manual says "somewhat more optimized" */
%option batch

/* enable scanner to generate debug output. disable this for release
 * versions. */
%option warn

/* no support for include files is planned */
%option yywrap nounput 

/* enables the use of start condition stacks */
%option stack


%{ /*** C/C++ Declarations ***/

#include "syntax/lexer.h"

#include "syntax/term/term.h"

using trust::MapperRange;
using trust::Scanner;
using trust::Term;
using trust::TermID;
using trust::TermPtr;

/* Дублирующееся сообщение line-continuation — один источник (id владелец текста в syntax/util/diag.hpp). */
#define TRUST_LINE_CONTINUATION_ERROR trust::syntax::ErrorId::LineContinuationSpacing

/* import the parser's token type into a local typedef */
typedef trust::parser::token token;
typedef trust::parser::token_type token_type;


/* By default yylex returns int, we use token_type. Unfortunately yyterminate
 * by default returns 0, which is not of token_type. */
#define yyterminate() return token::END

/* This disables inclusion of unistd.h, which is not available under Visual C++
 * on Win32. The C++ scanner uses STL streams instead. */
#define YY_NO_UNISTD_H

/* Отслеживает абсолютную позицию в исходном тексте после каждого токена.
 * Выполняется перед действием каждого правила, после того, как yytext и yyleng установлены. */
#define YY_USER_ACTION m_current_pos += yyleng;

/* Создаёт Term с позицией в исходном коде. Диапазон (1-based) строит
 * Scanner::currentTokenRange() - единственное место конверсии offset→range в лексере. */
#define YY_MKRANGE(len) currentTokenRange(len)

#define YY_TOKEN(tok) \
    do { \
        *yylval = Term::Create(TermID::tok, token::tok, tokenText().data(), yyleng, YY_MKRANGE(yyleng)); \
        return token::tok; \
    } while (0)

/* Токен с TermID, отличным от имени bison-токена (документирующие комментарии:
 * TermID::DOCUMENT + token::DOCUMENT_INLINE). */
#define YY_TOKEN_AS(id, tok) \
    do { \
        *yylval = Term::Create(TermID::id, token::tok, tokenText().data(), yyleng, YY_MKRANGE(yyleng)); \
        return token::tok; \
    } while (0)

/* Создаёт токен из указателя на данные (ptr, len) - для извлечения из исходного текста.
 * Диапазон строится от m_content_begin (0-based индекс в исходник) до конца содержимого.
 * Для source-map диапазон должен быть 1-based → +1 к begin и end. */
#define YY_TOKEN_SRC(tok, ptr, len) \
    do { \
        trust::MapperRange _rng(m_srcIdx, m_content_begin + 1, m_content_begin + (len) + 1); \
        *yylval = Term::Create(TermID::tok, token::tok, (ptr), (len), _rng); \
        return token::tok; \
    } while (0)

/* Создаёт токен из указателя на данные (ptr, len) с TermID, отличным от имени bison-токена
 * (блочный хвостовой док: TermID::DOCUMENT + token::DOCUMENT_INLINE). */ \
#define YY_TOKEN_SRC_AS(id, tok, ptr, len) \
    do { \
        trust::MapperRange _rng(m_srcIdx, m_content_begin + 1, m_content_begin + (len) + 1); \
        *yylval = Term::Create(TermID::id, token::tok, (ptr), (len), _rng); \
        return token::tok; \
    } while (0)

/* Новая лексика определения макросов (без оператора `:=`):
 *   @@ <имя> @@ <seq-тело> @@@@;    - обычный макрос (тело = последовательность лексем)
 *   @@ <имя> @@@ <str-тело> @@@@;   - текстовый макрос (тело = строка)
 *   @@ <имя> @@@@;                  - удаление макроса (MACRO_DEL)
 * Принципы: однозначное начало (`@@`), середина определяет тип тела
 * (`@@` -> seq, `@@@` -> str), универсальный терминатор (`@@@@`).
 * Фаза отслеживается счётчиком m_macro_count (владеет только лексер):
 *   0 - вне макроса; 1 - внутри имени; 2 - внутри seq-тела.
 *
 * Лексемы-представители маркеров (инертные токены внутри тел макросов):
 *   @\@@   -> MACRO_LEXEME     (маркер @@,  действие macroSeqAction)
 *   @\@@@  -> MACRO_STR_LEXEME (маркер @@@, действие macroStrAction)
 *   @\@4   -> MACRO_DEL_LEXEME (маркер @@@@, действие macroDelAction)
 *   @\@@@@ -> MACRO_DEL_LEXEME (алиас @\@4, для совместимости)
 * Если тело макроса равно ровно одной такой лексеме - имя макроса становится
 * маркером (привязывается к токену). Распознавание выполняется в GetNextToken
 * по имени (Macro::MarkerToken), а не правилом flex. Сырые маркеры
 * @@/@@@/@@@@ обрабатываются лексером напрямую (Scanner::macroSeqAction/...).
 */


%}

alpha   [A-Za-z]
U1      [\x80-\xbf]
U2      [\xc2-\xdf]
U3      [\xe0-\xef]
U4      [\xf0-\xf4]
ualpha  {alpha}|{U2}{U1}|{U3}{U1}{U1}|{U4}{U1}{U1}{U1}

/* запрет использования U+202A, U+202B, U+202C, U+202D, U+202E, U+2066, U+2067, U+2068, U+2069, U+061C, U+200E и U+200F */


/*
sign        ::=  "+" | "-"
infinity    ::=  "Infinity" | "inf"
nan         ::=  "nan"
digit       ::=  <a Unicode decimal digit, i.e. characters in Unicode general category Nd>
digitpart   ::=  digit (["_"] digit)*
number      ::=  [digitpart] "." digitpart | digitpart ["."]
exponent    ::=  ("e" | "E") ["+" | "-"] digitpart
floatnumber ::=  number [exponent]
floatvalue  ::=  [sign] (floatnumber | infinity | nan)
*/

digit   [0-9]
/* In numbers, it is allowed to separate digits using a handwriting symbol... */
integer {digit}([_]?{digit}+)*

/* Склейка строк внутри длинных литералов: обратный слэш в конце строки сразу перед
 * переводом строки (LF или CRLF). Между '\' и переводом строки не должно быть пробелов. */
linecont \\\r?\n

/* Длинное целое: группы цифр (с `_`-разделителями), между которыми допустима склейка
 * строк `linecont` - чтобы длинное целое (в т.ч. числитель/знаменатель рационала)
 * можно было переносить по строкам частями. */
longint  {integer}({linecont}{integer})*
/* C++-подобные префиксы целочисленных литералов: hex/bin/octal.
 * Bare-0-octal НЕ поддержан (современный тренд): `010` остаётся десятичным,
 * восьмеричное задаётся явно `0o...`. `_` — разделитель разрядов между цифрами. */
hexint  0[xX][0-9a-fA-F]([_]?[0-9a-fA-F])*
binint  0[bB][01]([_]?[01])*
octint  0[oO][0-7]([_]?[0-7])*
name    ({ualpha}|[_])({ualpha}|{digit}|[_])*
/* macro   @({ualpha}|[_])?({name})? */

number1 {digit}+\.{digit}+([eE][-+]?{digit}+)?
number2 ({digit}+\.([eE][-+]?)?)?{digit}+
/* Научная запись с ЦЕЛОЙ мантиссой (`1e-12`, `2E+3`): C++-совместимая форма. Длиннее
 * `longint`/`number2`, поэтому flex выбирает её; десятичная точка не требуется. */
sciint  {integer}[eE][-+]?{integer}
number  ({number1}|{number2}|{sciint})

/* number  [-+]?{integer}[.]{integer}([eE][-+]?[0-9]+)? */

/* field   \.({name}|{digit})+ */

/* local   $({ualpha}|[_])?({name}|{digit})? */

/* The first digit character is allowed in module names because they are filenames... */
/* The module name uses only lowercase letters of the Latin alphabet.
   The first character cannot be an underscore, but this check occurs at the level 
   of parsing the syntax tree and checking for the presence of the file. */
module_tail ({ualpha}|[_]|{digit})+
module_name \\{module_tail}
module_part \\{module_tail}
module      \\?{module_name}+


%x state_COMMENT
%x state_STRING
%x state_DOCUMENT
%x state_DOCUMENT_INLINE
%x state_EMBED
%x state_MACRO_STR
%x state_SYSTEM_NAME
%x state_RAW_SEQUENCE
%x state_RAW_STRING
%x state_RAW_BODY

%% /*** Regular Expressions Part ***/

[ \t\r\n]+  /* skip - иначе flex ECHO выводит пробельные символы в yyout (std::cout) и ломает LSP-фрейминг */
\\[ \t]+\r?\n      { reportLexerError(TRUST_LINE_CONTINUATION_ERROR, currentTokenRange()); }

"/*"        { yy_push_state(state_COMMENT); }

<state_COMMENT>{
  "/*"      { yy_push_state(state_COMMENT); }
  "*/"      { yy_pop_state(); }
  <<EOF>>   { LexerError("Unterminated /* */ comment"); yyterminate(); }
  (.|\n)    /* skip */
}






"@##"           YY_TOKEN(MACRO_CONCAT);
"@#'"           YY_TOKEN(MACRO_TOSTR);
"@#\""          YY_TOKEN(MACRO_TOSTR);
"@#"            YY_TOKEN(MACRO_TOSTR);

"@$"{name}      YY_TOKEN(MACRO_ARGNAME);
"@$"[0-9]+("."[1-9])?  YY_TOKEN(MACRO_ARGPOS);

"@$..."[1-9]?   YY_TOKEN(MACRO_ARGUMENT);
"@$"[0-9]+"..."   YY_TOKEN(MACRO_ARGUMENT); /* группа G: все элементы (@$1... = группа 1) */
"@$*"("."[1-9])? YY_TOKEN(MACRO_ARGUMENT);
"@$#"[0-9]*    YY_TOKEN(MACRO_ARGCOUNT); /* @$# - группа 1; @$#G - группа G */
"@$"[0-9]+".#"  YY_TOKEN(MACRO_ARGCOUNT); /* @$G.# - кол-во группы G (симм. @$G.N) */

"/**/"     /* skip */;

"/**<"     {
                yy_push_state(state_DOCUMENT_INLINE);
                m_content_begin = m_current_pos - yyleng;
            }

"/**"      {
                yy_push_state(state_DOCUMENT);
                m_content_begin = m_current_pos - yyleng;
            }

<state_DOCUMENT>{

"/*"            { LexerError("Document comments cannot be nested!"); }


              /* skip */

"*/"            {
                    yy_pop_state();
                    auto src = m_ctx.source().source(m_srcIdx);
                    int len = contentLength(true);
                    YY_TOKEN_SRC(DOCUMENT, src.data() + m_content_begin, len);
                }

<<EOF>>         { LexerError("Unterminated /** */ doc comment"); yyterminate(); }

.               /* skip */

} /* End of state_DOCUMENT state */

<state_DOCUMENT_INLINE>{

"/*"            { LexerError("Document comments cannot be nested!"); }

\n              /* skip */

"*/"            {
                    yy_pop_state();
                    auto src = m_ctx.source().source(m_srcIdx);
                    int len = contentLength(true);
                    YY_TOKEN_SRC_AS(DOCUMENT, DOCUMENT_INLINE, src.data() + m_content_begin, len);
                }

<<EOF>>         { LexerError("Unterminated /**< */ trailing doc comment"); yyterminate(); }

.               /* skip */

} /* End of state_DOCUMENT_INLINE state */

"///<"[^\n]* YY_TOKEN_AS(DOCUMENT, DOCUMENT_INLINE);

"///"[^\n]*  YY_TOKEN_AS(DOCUMENT, DOCUMENT);

"##<"[^\n]* YY_TOKEN_AS(DOCUMENT, DOCUMENT_INLINE);

"##"[^\n]*  YY_TOKEN_AS(DOCUMENT, DOCUMENT);

"#"[^\n]* { /* skip */ }

"{%"         {
                yy_push_state(state_EMBED);
                m_content_begin = m_current_pos;
            }

<state_EMBED>{

.                   /* skip */

\n              /* skip */

"%}"            {
                    yy_pop_state();
                    auto src = m_ctx.source().source(m_srcIdx);
                    int len = contentLength(false);
                    YY_TOKEN_SRC(EMBED, src.data() + m_content_begin, len);
                }

<<EOF>>         { LexerError("Unterminated source code {% %}"); yyterminate(); }

} /* End of state_EMBED state */



"@\\@@"         YY_TOKEN(MACRO_LEXEME);
"@\\@@@"        YY_TOKEN(MACRO_STR_LEXEME);
"@\\@4"         YY_TOKEN(MACRO_DEL_LEXEME);
"@\\@@@@"       YY_TOKEN(MACRO_DEL_LEXEME); /* та же лексема в полной записи: редакторская regex-подстановка должна видеть один токен */

"@@@@"      {
                TermPtr _t;
                if (macroDelAction(_t)) { *yylval = std::move(_t); return token::MACRO_DEL; }
            }

"@@@"       {
                TermPtr _t;
                if (macroStrAction(_t)) { *yylval = std::move(_t); return token::MACRO_SEQ; }
            }

"@@"        {
                TermPtr _t;
                if (macroSeqAction(_t)) { *yylval = std::move(_t); return token::MACRO_SEQ; }
            }

<state_MACRO_STR>{

\n              /* skip */

.               /* skip */

"@@@@"           {
                    yy_pop_state();
                    m_macro_count = 0;
                    m_inMacroSeq = false;
                    auto src = m_ctx.source().source(m_srcIdx);
                    int len = contentLength(false);
                    YY_TOKEN_SRC(MACRO_STR, src.data() + m_content_begin, len);
                }

<<EOF>>         { m_macro_count = 0; m_inMacroSeq = false; LexerError("Unterminated macro str @@@@ ... @@@@"); yyterminate(); }

} /* End of state_MACRO_STR state */


[uU]8R["'] {
                yy_push_state(state_RAW_STRING);
                m_raw_closing = ")";
                m_raw_closing += yytext[3];
                m_raw_term = TermID::STRCHAR8;
                m_raw_token = token::STRCHAR8;
            }

[uU]R["'] {
                yy_push_state(state_RAW_STRING);
                m_raw_closing = ")";
                m_raw_closing += yytext[2];
                /* uR'…' — UTF-16, UR'…' — UTF-32 (та же схема префиксов, что у обычных строк). */
                const bool utf32 = (yytext[0] == 'U');
                m_raw_term = utf32 ? TermID::STRCHAR32 : TermID::STRCHAR16;
                m_raw_token = utf32 ? token::STRCHAR32 : token::STRCHAR16;
            }

LR["'] {
                yy_push_state(state_RAW_STRING);
                m_raw_closing = ")";
                m_raw_closing += yytext[2];
                m_raw_term = TermID::STRWCHAR;
                m_raw_token = token::STRWCHAR;
            }
R["']    {
                yy_push_state(state_RAW_STRING);
                m_raw_closing = ")";
                m_raw_closing += yytext[1];
                /* Непрефиксный raw: R"…" — StrChar, R'…' — StrTChar (выбираемое семейство). */
                const bool wide = (yytext[1] == '\'');
                m_raw_term = wide ? TermID::STRTCHAR : TermID::STRCHAR;
                m_raw_token = wide ? token::STRTCHAR : token::STRCHAR;
            }

<state_RAW_STRING>{
  [A-Za-z0-9_]+  {
                     m_raw_closing.insert(1, yytext, yyleng);
                 }
  "("        {
                 yy_push_state(state_RAW_BODY);
                 m_content_begin = m_current_pos;
             }
  ")"        { LexerError("Raw string delimiter must be followed by '('"); }
  \n         { LexerError("Newline in raw string delimiter"); }
  .          { LexerError("Invalid character in raw string delimiter"); }
  <<EOF>>    { LexerError("Unterminated raw string delimiter"); yyterminate(); }
}

<state_RAW_BODY>{

  \n              ; /* skip - flex пропускает, YY_USER_ACTION обновляет позицию */

  [^)\n]+         ; /* skip - flex пропускает, YY_USER_ACTION обновляет позицию */

  ")"        {
                 /* Проверяем closing delimiter напрямую в исходном тексте через смещение.
                  * m_raw_closing хранит полный закрывающий маркер: ) + разделитель + кавычка.
                  * Например для R"foo(...)foo" m_raw_closing = ")foo\"" (5 символов). */
                 auto src = m_ctx.source().source(m_srcIdx);
                 int closing_len = static_cast<int>(m_raw_closing.size());
                 int pos = m_current_pos - yyleng; /* позиция символа ')' в исходнике */
                 bool match = (pos + closing_len <= static_cast<int>(src.size()) &&
                               src.compare(pos, closing_len, m_raw_closing) == 0);
                 if (match) {
                     /* Синхронизируем буфер flex - потребляем оставшиеся символы closing delimiter */
                     for (int i = 1; i < closing_len; ++i) {
                         yyinput();
                     }
                     yy_pop_state(); /* RAW_BODY */
                     yy_pop_state(); /* RAW_STRING */
                     int body_len = contentLength(false);
                     // yyinput() не проходит через YY_USER_ACTION: позиция курсора обязана
                     // учитывать потреблённые символы закрывающего маркера, иначе следующий токен
                     // после raw-литерала получает смещённый range/text.
                     m_current_pos += closing_len - 1;
                     // Вид raw-литерала задан префиксом (u8/u/U/L) либо ограничителем (R" — StrChar, R' — StrTChar).
                     *yylval = buildRawStringLiteralTerm(m_raw_term, m_raw_token, src.data() + m_content_begin, body_len);
                     return m_raw_token;
                 }
                 /* Не совпало - flex сам продолжит сканирование после ')'.
                  * Символы не нужно возвращать или сохранять: YY_USER_ACTION уже обновил
                  * m_current_pos, а flex продолжит с позиции после ')'. */
             }

  <<EOF>>    { LexerError("Unterminated raw string"); yyterminate(); }

} /* End of state_RAW_BODY state */


u8\"     { /* UTF-8 строка: u8"…" → StrChar8 */ 
            BEGIN(state_STRING);
            m_string_quote = '"';
            m_string_term = TermID::STRCHAR8;
            m_string_token = token::STRCHAR8;
            m_content_begin = m_current_pos;
}

u\"      { /* UTF-16 строка: u"…" → StrChar16 */
            BEGIN(state_STRING);
            m_string_quote = '"';
            m_string_term = TermID::STRCHAR16;
            m_string_token = token::STRCHAR16;
            m_content_begin = m_current_pos;
}

U\"      { /* UTF-32 строка: U"…" → StrChar32 */
            BEGIN(state_STRING);
            m_string_quote = '"';
            m_string_term = TermID::STRCHAR32;
            m_string_token = token::STRCHAR32;
            m_content_begin = m_current_pos;
}

L\"      { /* широкая строка с префиксом: L"…" → StrWChar */
            BEGIN(state_STRING);
            m_string_quote = '"';
            m_string_term = TermID::STRWCHAR;
            m_string_token = token::STRWCHAR;
            m_content_begin = m_current_pos;
}

\"      { /* узкая строка: состояние state_STRING, закрытие — по m_string_quote */
            BEGIN(state_STRING);
            m_string_quote = '"';
            m_string_term = TermID::STRCHAR;
            m_string_token = token::STRCHAR;
            m_content_begin = m_current_pos;
}

'      { /* строка выбираемого семейства TChar: то же состояние, кавычка ' и вид терма */ 
            BEGIN(state_STRING);
            m_string_quote = '\'';
            m_string_term = TermID::STRTCHAR;
            m_string_token = token::STRTCHAR;
            m_content_begin = m_current_pos;
}

<state_STRING>{

[\"']    { /* закрывающая кавычка ТОГО ЖЕ вида; другая кавычка — обычный текст */
            if (yytext[0] == m_string_quote) {
                BEGIN(INITIAL);
                auto src = m_ctx.source().source(m_srcIdx);
                *yylval = buildStringLiteralTerm(m_string_term, m_string_token, src.data() + m_content_begin, contentLength(false));
                return m_string_token;
            }
        }

\n      {
            /* generate error message */
            LexerError("Unterminated string constant");
        }

{linecont}      { /* line continuation \\'+перевод строки: строка продолжается; маркер убирается при закрытии */ }

\\[ \t]+\r?\n      {
            reportLexerError(TRUST_LINE_CONTINUATION_ERROR, currentTokenRange());
        }

\\.      /* skip - ordinary escape sequences preserved as-is in source */ ;
[^\\\\"'\n]+ /* skip - ordinary text */ ;

} /* End of state_STRING state*/


"``"      { yy_push_state(state_RAW_SEQUENCE);
            m_content_begin = m_current_pos; }

<state_RAW_SEQUENCE>{
  "``"      { yy_pop_state();
              auto src = m_ctx.source().source(m_srcIdx);
              int len = contentLength(false);
              YY_TOKEN_SRC(RAW_SEQUENCE, src.data() + m_content_begin, len); }
  \n        /* skip */
  .         /* skip */
  <<EOF>>   { LexerError("Unterminated `` raw sequence"); yyterminate(); }
}

`         { yy_push_state(state_SYSTEM_NAME);
            m_content_begin = m_current_pos; }

<state_SYSTEM_NAME>{
  `         { yy_pop_state();
              auto src = m_ctx.source().source(m_srcIdx);
              int len = contentLength(false);
              YY_TOKEN_SRC(SYSTEM_NAME, src.data() + m_content_begin, len); }
  [^ \t\r\n`]+ /* skip */
  [ \t\r\n]  LexerError("Whitespace not allowed in SYMBOL");
  <<EOF>>    LexerError("Unterminated ` SYSTEM_NAME"); yyterminate();
}


    /*   "1j-0.2"   "1.333+0.e10j"    (ведущий знак — унарный MINUS, не часть литерала) */

{number}[-+]{number}j  YY_TOKEN(COMPLEX);
{number}[-+]{number}i  YY_TOKEN(COMPLEX);
{number}j[-+]{number}  YY_TOKEN(COMPLEX);
{number}i[-+]{number}  YY_TOKEN(COMPLEX);

{number}j  YY_TOKEN(COMPLEX);
{number}i  YY_TOKEN(COMPLEX);

{hexint} {
            *yylval = buildNumberTerm(TermID::INTEGER, token::INTEGER, yytext, yyleng);
            return token::INTEGER;
        }
{binint} {
            *yylval = buildNumberTerm(TermID::INTEGER, token::INTEGER, yytext, yyleng);
            return token::INTEGER;
        }
{octint} {
            *yylval = buildNumberTerm(TermID::INTEGER, token::INTEGER, yytext, yyleng);
            return token::INTEGER;
        }

{longint}\\-?{longint} {
            *yylval = buildNumberTerm(TermID::RATIONAL, token::RATIONAL, yytext, yyleng);
            return token::RATIONAL;
        }
{longint} {
            *yylval = buildNumberTerm(TermID::INTEGER, token::INTEGER, yytext, yyleng);
            return token::INTEGER;
        }

{number}        YY_TOKEN(NUMBER);


"$"[0-9]+"^"?   YY_TOKEN(ARGUMENT);

"_"         YY_TOKEN(NONE);  /* «_» - отдельная лексема NONE (none-значение, catch-any), не NAME */
{name}"^"?  { checkMixedEncodingIdentifier(); YY_TOKEN(NAME); }
"."{name}"^"?  YY_TOKEN(DOTNAME); /* dot-сигил `.name` - один токен (защита имени от макроса); `.` остаётся для `d.1` */
"?""."{name}"^"?  YY_TOKEN(SAFE_DOTNAME); /* safe-dot-сигил `?.name` - безопасный доступ к полю Optional */
@{name}"^"? YY_TOKEN(MACRO);
${name}"^"? YY_TOKEN(LOCAL);
"\\\\\\"{module_tail}{module_name}*    YY_TOKEN(MODULE);
"\\$$"      YY_TOKEN(MODULE);  /* current file */
"\\\\$$"{module_part}*    YY_TOKEN(MODULE);  /* current dir */
"\\\\\\$$"{module_part}* YY_TOKEN(MODULE); /* package root */
{module}    YY_TOKEN(MODULE);

"$..."      YY_TOKEN(LOCAL);  /* For statement macros */
"..."       YY_TOKEN(ELLIPSIS);
".."        YY_TOKEN(RANGE);
"<->"       YY_TOKEN(REPEAT);
"-->"       YY_TOKEN(FOLLOW);

        /* Creating and assigning */
"::-"       YY_TOKEN(ALIAS_TYPE);
":-"        YY_TOKEN(ALIAS_NAME);
"::="       YY_TOKEN(CREATE_TYPE);
":="        YY_TOKEN(CREATE_NAME);
"[]="       YY_TOKEN(APPEND);

":=:"       YY_TOKEN(SWAP);

"::"        YY_TOKEN(NAMESPACE);
"$*"        YY_TOKEN(ARGS);
"$^"        YY_TOKEN(NAME);
"$$"        YY_TOKEN(NAME);
"\\\\"      YY_TOKEN(MODULE);

"\\\\\\"    YY_TOKEN(MODULE);

"@::"       YY_TOKEN(MACRO_CONTEXT);
"@$$"       YY_TOKEN(MACRO_CONTEXT);
"$::"       YY_TOKEN(MACRO_CONTEXT);

"@["        {
                ++m_attr_depth;
                YY_TOKEN(ATTRIBUTE);
            }
"@]"        {
                // Каноническое закрытие атрибута: счётчики возвращаются в исходное состояние.
                if (m_attr_depth > 0) {
                    --m_attr_depth;
                    m_attr_bracket_depth = 0;
                }
                YY_TOKEN(ATTR_COMPLETE);
            }

        /* Trust contracts (единая форма @{ [kind:] expr @}) - маркеры с ведущим @ */
"@{"        YY_TOKEN(TRUST_BEGIN);
"@}"        YY_TOKEN(TRUST_END);
"@("        YY_TOKEN(TRUST_ELEM_BEGIN);
"@)"        YY_TOKEN(TRUST_ELEM_END);

"@\\,"      YY_TOKEN(COMMA_LEXEME);

        /* AST */
        /* Передачи/ожидания управления - единое обрамление |...|:
         *   исход %|  /  %| v |%  (неименованный = throw, именованный = return)
         *   break   |>|               (вперёд, за пределы цикла)
         *   continue|<|               (назад, к началу цикла)
         *   yield   |^|  /  |^| v |^| (корутинная передача; симметричная форма)
         *   await   |*|  /  |*| a |*| (ожидание; счёт звёзд - квантор)
         * Перехват исключений - блок {| ... |} (нативный try/catch). */
"%|%"        YY_TOKEN(TRANSFER_RETHROW);
"%|"        YY_TOKEN(TRANSFER_BEGIN);
"|%"        YY_TOKEN(TRANSFER_END);
"|>|"       YY_TOKEN(TRANSFER_BREAK);
"|<|"       YY_TOKEN(TRANSFER_CONTINUE);
"|^|"       YY_TOKEN(YIELD);

        /* Blocks */
"{|"        m_braceStack.push_back(TermID::BLOCK_TRY); YY_TOKEN(TRY_ALL_BEGIN);
"|}"        checkBraceClose(TermID::BLOCK_TRY); YY_TOKEN(TRY_ALL_END);


"//"        YY_TOKEN(OPERATOR_DIV);
"+="        YY_TOKEN(OP_ASSIGN);
"-="        YY_TOKEN(OP_ASSIGN);
"*="        YY_TOKEN(OP_ASSIGN);
"/="        YY_TOKEN(OP_ASSIGN);
"//="       YY_TOKEN(OP_ASSIGN);
"%="        YY_TOKEN(OP_ASSIGN);

    /* Инкремент/декремент. Двухсимвольные токены: flex longest-match предпочитает их
     * односимвольным PLUS/MINUS, а более длинные `-->` (FOLLOW) / `<->` (REPEAT) - им.
     * Префикс (`++x`) / постфикс (`x++`) различает ГРАММАТИКА (слот операнда), не лексер. */
"++"        YY_TOKEN(OP_INC);
"--"        YY_TOKEN(OP_DEC);

"||"        YY_TOKEN(OP_LOGICAL);
"&&"        YY_TOKEN(OPERATOR_AND);

    /* Links and dereference. Вид ссылки задаётся только символьно (`&`/`&!`/`&*`/`&?`);
     * суффикс `^` — иммутабельность (`&^` — const-ссылка, `&!^`/`&*^`/`&?^` — const-владельцы).
     * `&!` — unique (второй символ `!`); логический И `&&` — отдельный токен OPERATOR_AND
     * (`&!` длиннее `&` — flex longest-match предпочитает маркер односимвольному AMP). */
"&^"        YY_TOKEN(OPERATOR_PTR);
"&!"        YY_TOKEN(OPERATOR_PTR);
"&!^"       YY_TOKEN(OPERATOR_PTR);
"&*"        YY_TOKEN(OPERATOR_PTR);
"&*^"       YY_TOKEN(OPERATOR_PTR);
"&?"        YY_TOKEN(OPERATOR_PTR);
"&?^"       YY_TOKEN(OPERATOR_PTR);

    /* Нативные (сырые) C++ операторы ссылок `%&`/`%*` УДАЛЕНЫ: краткая символьная нотация
     * нативной оси устранена. Нативные виды `ptr`/`ref` (переходная ось совместимости)
     * задаются только явным атрибутом `@[reftype("ptr"|"ref")@]`. Префикс `%` нативных ИМЁН
     * (`%std::sqrt`) сохраняется. */

"*^"        YY_TOKEN(TAKE_CONST);
    /* Групповой захват ссылок (`with(...)`/DSL `@with`): оператор `|&| ( ... ) { ... }`
     * (по образцу операторов передач `|*|`/`|^|`; `&` — тема «ссылка/захват»). Токена `**`
     * нет: `**` — два `STAR` (двойное разыменование `**w`). */
"|&|"       YY_TOKEN(WITH);


    /* Bitwise operators. `.>>.` — сдвиг вправо ПО ЗНАКУ типа: для signed — арифметический
     * (`bvashr`), для unsigned — логический (`bvlshr`). `.>.` — ВСЕГДА логический
     * (беззнаковый, `bvlshr`). Это не дубли: глифы различают вид сдвига. */
".>."        YY_TOKEN(OP_BITWISE);
".<."        YY_TOKEN(OP_BITWISE);
".>>."        YY_TOKEN(OP_BITWISE);
".&."        YY_TOKEN(OP_BITWISE);
".|."        YY_TOKEN(OP_BITWISE);
".^."        YY_TOKEN(OP_BITWISE);
".~."        YY_TOKEN(OP_BITWISE);

"~~>?"      YY_TOKEN(OP_CAST_EXACT_SAFE);
"~~>"       YY_TOKEN(OP_CAST_EXACT);
"~~~"       YY_TOKEN(OPERATOR_DUCK);
"~~"        YY_TOKEN(OPERATOR_DUCK);
"<~~"       YY_TOKEN(OP_COMPARE);
"<~"        YY_TOKEN(OP_COMPARE);
"==="       YY_TOKEN(OP_COMPARE);
"=="        YY_TOKEN(OP_COMPARE);
"!=="       YY_TOKEN(OP_COMPARE);
"!="        YY_TOKEN(OP_COMPARE);
"<="        YY_TOKEN(OP_COMPARE);
">="        YY_TOKEN(OPERATOR_ANGLE_EQ);

    /* Динамический номинальный каст: `~>` (провал -> исход) и `~>?` (значение или пусто).
     * В семействе `~` (проверка типа); `>` — «приведи и верни значение». flex longest-match:
     * `~>?` (3) предпочтительнее `~>` (2) предпочтительнее `~` (1). */
"~>?"       YY_TOKEN(OP_CAST_SAFE);
"~>"        YY_TOKEN(OP_CAST);

    /* Coalescing `??` (двухсимвольный; longest-match предпочитает его `?` OPTIONAL).
     * `a ?? b` — значение левого `Optional<T>` либо правый операнд (значение-по-умолчанию). */
"??"        YY_TOKEN(OP_COALESCE);

    /* Async: операции над awaitable/корутиной (обрамление передач |...|; счёт звёзд - квантор).
     *   await     |*|    (один;        симметричная форма: |*| a |*|)
     *   await-all |**|   (ВСЕ;        |**| (a, b)  - аналог when_all)
     *   await-any |***|  (ХОТЯ БЫ ОДИН; |***| (a, b) - аналог when_any)
     *   yield     |^|    (обрамление передач; симметричная форма: |^| v |^|) */
"|***|"     YY_TOKEN(WHEN_ANY);
"|**|"      YY_TOKEN(WHEN_ALL);
"|*|"       YY_TOKEN(AWAIT);



"{"     {
            // терм-маркер внутри @@ ... @@: не открывающий блок
            if (!m_inMacroSeq) m_braceStack.push_back(TermID::LBRACE);
            YY_TOKEN(LBRACE);
        }
"}"     {
            if (!m_inMacroSeq) checkBraceClose(TermID::LBRACE);
            YY_TOKEN(RBRACE);
        }

"("     YY_TOKEN(LPAREN);
")"     YY_TOKEN(RPAREN);
"["     {
            // Внутри атрибута `[` открывает вложенный массив/индекс в параметрах: его `]`
            // не должен закрывать сам атрибут.
            if (m_attr_depth > 0) {
                ++m_attr_bracket_depth;
            }
            YY_TOKEN(LBRACKET);
        }
"]"     {
            if (m_attr_depth > 0) {
                if (m_attr_bracket_depth == 0) {
                    // Равнозначная форма закрытия атрибута: `@[name@]` (без '@' перед ']').
                    --m_attr_depth;
                    reportAttrClosingSigil();
                    YY_TOKEN(ATTR_COMPLETE);
                }
                --m_attr_bracket_depth;
            }
            YY_TOKEN(RBRACKET);
        }
";"     YY_TOKEN(SEMICOLON);
","     YY_TOKEN(COMMA);
"."     YY_TOKEN(DOT);
":"     YY_TOKEN(COLON);
"="     YY_TOKEN(EQ);
"+"     YY_TOKEN(PLUS);
"-"     YY_TOKEN(MINUS);
"*"     YY_TOKEN(STAR);
"/"     YY_TOKEN(SLASH);
"%"     YY_TOKEN(PERCENT);
"&"     YY_TOKEN(AMP);
"|"     YY_TOKEN(PIPE);
"^"     YY_TOKEN(CARET);
"~"     YY_TOKEN(TILDE);
"!"     YY_TOKEN(NOT);
"?"     YY_TOKEN(OPTIONAL);
"@"     YY_TOKEN(AT);
"$"     YY_TOKEN(DOLLAR);
"<"     YY_TOKEN(LT);
">"     YY_TOKEN(GT);


<<EOF>>     {
    *yylval = Term::Create(TermID::END, "", YY_MKRANGE(0), token::END);
    return token::END;
}

. {
    /* Незнаю, нужны ли нераспознанные символы? Раньше планировалось с их помощью расширять синтаксис языковых конструкций, 
    * но это относится к парсеру и не может изменяться динамически в зависимости от наличия существующий объектов и определений.
    * Если относится к символам как к идентификаторам на других языках, то опять же это лучше делать на уровне лексера и парсера,
    * чтобы еще при обработке исходников вместо создания неопределнных последовательностьей возникала ошибка времени компиляции,
    * а не передача отдельных символов как не распознанных терминалов.
    */        
    LexerError("Unexpected character");
}

%%

void Scanner::enterMacroStr() {
    yy_push_state(state_MACRO_STR);
}
