#pragma once

#include <cassert>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include "location/location.hpp"
#include "utils/partial_switch.hpp"

namespace trust {

// Forward declarations
class Term;
typedef std::shared_ptr<Term> TermPtr;
class Macro;
using MacroPtr = std::shared_ptr<Macro>;
using PostLexerType = std::vector<std::string>;
// Единое представление последовательности TermPtr: верхнеуровневая sequence
// модуля, вложенные блоки '{ ... }' и тела конструкций - всё хранится в поле
// Term::m_sequence типа SequenceType (см. термин «Sequence» в MEMORY.md).
typedef std::vector<TermPtr> SequenceType;

// TERMS - единый источник всех TermID (терминалы грамматики + AST-узлы).
// Формат: _(NAME, Kind)       - AST-узел/маркер без bison-терминала (лексемы-литерала нет);
//         _(NAME, Kind, T)    - терминал, попадающий в автогенерацию %token.
// Kind - любой ParserToken::Kind ... Маркер T означает только bison-терминал (кроме END,
// который объявлен отдельно как %token END 0). Имена в TERMS и SYMBOL_TOKENS не дублируются.
#define TERMS(_)                                                                                                          \
    /* -- Не-терминалы: реализованные Kind -- */                                                                          \
    _(NONE, END, T)                                                                                                       \
    _(SEQUENCE, ScopeBlock)                                                                                               \
    _(BLOCK, ScopeBlock)                                                                                                  \
    _(BLOCK_TRY, ScopeBlock)                                                                                              \
    _(STATIC, Ident)                                                                                                      \
    _(TYPE, TypeName)                                                                                                     \
    /* Резерв: грамматика TYPECAST/TYPEDUCK не производит (строит TYPE); обрабатываются только в дампе Term. */           \
    _(TYPECAST, TypeName)                                                                                                 \
    _(TYPEDUCK, TypeName)                                                                                                 \
    /* Набор допустимых типов `:A + :B` (объединение) / `-` (исключение):   */                                            \
    /* только в определении типа `Name ::= :A + :B;` и inline `:(:A + :B)`. */                                            \
    _(TYPE_SET, TypeSet)                                                                                                  \
    _(ASSIGN, AssignOp)                                                                                                   \
    _(INDEX, ArrayAccess)                                                                                                 \
    _(FIELD, MemberAccess)                                                                                                \
    /* `obj?.field` — безопасный доступ к полю Optional-объекта (AST-only носитель; грамматика). */                       \
    _(SAFE_FIELD, SafeField)                                                                                              \
    _(TENSOR, ArrayInit)                                                                                                  \
    _(DICT, DictLiteral)                                                                                                  \
    _(CLASS, StructDecl)                                                                                                  \
    /* Лямбда-выражение (FuncDecl-узел): capture-list в m_sequence, params в m_args, тело в m_right, */                   \
    /* тип возврата в m_type. Отличие от именованной функции - наличии списка захватов (FuncDecl::m_captures). */         \
    _(LAMBDA, FuncDecl)                                                                                                   \
    /* Немедленный вызов лямбды `( lambda )(args)` (каноническая обёрнутая форма): m_left - лямбда-терм, */               \
    /* m_args - аргументы вызова. Отдельный TermID (не NAME-вызов), т.к. callee - не идентификатор. */                    \
    _(LAMBDA_CALL, CallExpr)                                                                                              \
    /* -- Не-терминалы: trust-контракты (единая форма, kind в поле) -- */                                                 \
    _(TRUST_CONTRACT, TrustContract)                                                                                      \
    _(TRUST_ELEM, TrustElem)                                                                                              \
    /* Заполнение оставшихся позиций приёмника `... expr ...` (Sequence: m_body = [операнд]). */                          \
    _(FILLING, Filling)                                                                                                   \
    /* -- Не-терминалы: NotApplicable -- */                                                                               \
    _(COMMA_LEXEME, NotApplicable, T)                                                                                     \
    _(MACRO_LEXEME, NotApplicable, T)                                                                                     \
    _(MACRO_STR_LEXEME, NotApplicable, T)                                                                                 \
    _(MACRO_DEL_LEXEME, NotApplicable, T)                                                                                 \
    _(DOCUMENT_INLINE, NotApplicable, T)                                                                                  \
    /* -- Терминалы: маркеры trust-контрактов (в AST не переходят) -- */                                                  \
    _(TRUST_BEGIN, NotApplicable, T)                                                                                      \
    _(TRUST_END, NotApplicable, T)                                                                                        \
    /* -- Терминалы: маркеры терминов решателя (в AST не переходят) -- */                                                 \
    _(TRUST_ELEM_BEGIN, NotApplicable, T)                                                                                 \
    _(TRUST_ELEM_END, NotApplicable, T)                                                                                   \
    /* -- Терминалы: реализованные Kind -- */                                                                             \
    _(ATTRIBUTE, Attr, T)                                                                                                 \
    _(DOCUMENT, Document, T)                                                                                              \
    /* Единый оператор передачи исхода `%| value |%`: без метки - throw, с меткой - return. */                            \
    _(TRANSFER, ReturnStmt)                                                                                               \
    _(TRANSFER_RETHROW, ThrowStmt, T)                                                                                     \
    _(TRANSFER_BEGIN, NotApplicable, T)                                                                                   \
    _(TRANSFER_END, NotApplicable, T)                                                                                     \
    _(TRANSFER_BREAK, BreakStmt, T)                                                                                       \
    _(TRANSFER_CONTINUE, ContinueStmt, T)                                                                                 \
    _(NAME, Ident, T)                                                                                                     \
    /* Слитный dot-сигил: `.name` (`.` + имя) - защищённое имя поля/метода/метки. */                                      \
    /* Макропроцессор не видит NAME после DOT: защита от подстановки - на лексическом слое. */                            \
    _(DOTNAME, Ident, T)                                                                                                  \
    /* Слитный safe-dot-сигил: `?.name` - безопасный доступ к полю Optional-объекта. */                                   \
    _(SAFE_DOTNAME, Ident, T)                                                                                             \
    _(LOCAL, Ident, T)                                                                                                    \
    _(MACRO, Ident, T)                                                                                                    \
    _(MODULE, Ident, T)                                                                                                   \
    /* AST-only TermID: создаётся действием `native`, лексемы-литерала нет. */                                            \
    _(NATIVE, Ident)                                                                                                      \
    _(INTEGER, IntLiteral, T)                                                                                             \
    _(NUMBER, FloatLiteral, T)                                                                                            \
    _(COMPLEX, FloatLiteral, T)                                                                                           \
    _(RATIONAL, RationalLiteral, T)                                                                                       \
    _(STRWCHAR, StrWChar, T)                                                                                              \
    _(STRTCHAR, StrTChar, T)                                                                                              \
    _(STRCHAR, StrChar, T)                                                                                                \
    _(STRCHAR8, StrChar8, T)                                                                                              \
    _(STRCHAR16, StrChar16, T)                                                                                            \
    _(STRCHAR32, StrChar32, T)                                                                                            \
    _(SYSTEM_NAME, EmbedExpr, T)                                                                                          \
    _(ARGS, ArgsDictRef, T)                                                                                               \
    _(ARGUMENT, NamedArgument, T)                                                                                         \
    /* `:$0` — значение рантайм-дескриптора текущего объекта (typeid(*this)); AST-only (грамматика). */                   \
    _(CONTEXT_TYPE_VALUE, ContextTypeValue)                                                                               \
    _(MACRO_SEQ, EmbedExpr, T)                                                                                            \
    _(MACRO_STR, EmbedExpr, T)                                                                                            \
    _(RAW_SEQUENCE, EmbedExpr, T)                                                                                         \
    _(MACRO_DEL, EmbedExpr, T)                                                                                            \
    _(MACRO_TOSTR, EmbedExpr, T)                                                                                          \
    _(MACRO_CONCAT, EmbedExpr, T)                                                                                         \
    _(MACRO_ARGUMENT, EmbedExpr, T)                                                                                       \
    _(MACRO_ARGNAME, EmbedExpr, T)                                                                                        \
    _(MACRO_ARGPOS, EmbedExpr, T)                                                                                         \
    _(MACRO_ARGCOUNT, EmbedExpr, T)                                                                                       \
    _(CREATE_TYPE, TypeDecl, T)                                                                                           \
    /* `Name = ...` - ОПРЕДЕЛЕНИЕ ранее объявленного типа (не создание нового). */                                        \
    _(TYPE_DEFINE, TypeDecl)                                                                                              \
    /* `name :- target;` - АЛИАС ИМЕНИ: новое имя существующей сущности (сущность НЕ создаётся). */                       \
    _(ALIAS_NAME, FuncDecl, T)                                                                                            \
    /* `:A ::- T;` - АЛИАС ТИПА: второе имя существующего TypeId (новый тип НЕ создаётся). */                             \
    _(ALIAS_TYPE, TypeDecl, T)                                                                                            \
    _(CREATE_NAME, NameDecl, T)                                                                                           \
    /* `(name := expr)` — walrus: объявление-ВЫРАЖЕНИЕ (grammar переиспользует CREATE_NAME; AST-носитель). */             \
    _(WALRUS, WalrusExpr)                                                                                                 \
    _(APPEND, AppendStmt, T)                                                                                              \
    _(SWAP, AssignmentStmt, T)                                                                                            \
    _(OPERATOR_PTR, RefMakeExpr, T)                                                                                       \
    _(FOLLOW, IfStmt, T)                                                                                                  \
    /* Init-условие: объявления (m_sequence) + финальное условие (m_left); AST-only носитель. */                          \
    _(INIT_COND, InitCond)                                                                                                \
    /* AST-only: действия repeat создают WHILE/DOWHILE; литерал цикла - REPEAT (<->). */                                  \
    _(WHILE, WhileStmt)                                                                                                   \
    _(DOWHILE, DoWhileStmt)                                                                                               \
    _(MATCHING, MatchingStmt)                                                                                             \
    _(WITH, WithStmt, T)                                                                                                  \
    /* AST-only: действия take создают TAKE; литералы - STAR/TAKE_CONST. */                                               \
    _(TAKE, RefTakeExpr)                                                                                                  \
    _(RANGE, RangeExpr, T)                                                                                                \
    _(ELLIPSIS, Ellipsis, T)                                                                                              \
    _(OP_LOGICAL, LogicalOp, T)                                                                                           \
    _(OP_MATH, MathOp, T)                                                                                                 \
    _(OP_ASSIGN, AssignOp, T)                                                                                             \
    /* Инкремент/декремент `++`/`--` (префикс/постфикс различает слот операнда в Binary). */                              \
    _(OP_INC, IncDecOp, T)                                                                                                \
    _(OP_DEC, IncDecOp, T)                                                                                                \
    _(OP_COMPARE, CompareOp, T)                                                                                           \
    _(OP_BITWISE, BitwiseOp, T)                                                                                           \
    /* Coalescing `??` (Optional<T>): бинарный оператор, результат — значение T. */                                       \
    _(OP_COALESCE, CoalesceOp, T)                                                                                         \
    /* Динамический номинальный каст `~>`/`~>?`: бинарный оператор, результат — тип-цель (`~>`) / Optional<T> (`~>?`). */ \
    _(OP_CAST, CastOp, T)                                                                                                 \
    _(OP_CAST_SAFE, CastOp, T)                                                                                            \
    /* Точный номинальный каст `~~>`/`~~>?` (ровно тип-цель): строгая форма каст-семьи. */                                \
    _(OP_CAST_EXACT, CastOp, T)                                                                                           \
    _(OP_CAST_EXACT_SAFE, CastOp, T)                                                                                      \
    _(EMBED, EmbedExpr, T)                                                                                                \
    /* -- Терминалы: корутины и комбинаторы ожидания (реализованы) -- */                                                  \
    _(AWAIT, AwaitExpr, T)                                                                                                \
    _(YIELD, CoroutineYield, T)                                                                                           \
    _(WHEN_ALL, WhenAll, T)                                                                                               \
    _(WHEN_ANY, WhenAny, T)                                                                                               \
    /* -- Терминалы: синтаксические маркеры (в AST не попадают) -- */                                                     \
    _(NAMESPACE, NotApplicable, T)                                                                                        \
    _(ATTR_COMPLETE, NotApplicable, T)                                                                                    \
    _(OPERATOR_DIV, NotApplicable, T)                                                                                     \
    _(OPERATOR_AND, NotApplicable, T)                                                                                     \
    _(OPERATOR_ANGLE_EQ, NotApplicable, T)                                                                                \
    _(OPERATOR_DUCK, NotApplicable, T)                                                                                    \
    _(MACRO_CONTEXT, ContextMacro, T)                                                                                     \
    _(TRY_ALL_BEGIN, NotApplicable, T)                                                                                    \
    _(TRY_ALL_END, NotApplicable, T)                                                                                      \
    _(REPEAT, NotApplicable, T)                                                                                           \
    _(TAKE_CONST, NotApplicable, T)
// note: no trailing \ on last line

// SYMBOL_TOKENS - символьные терминалы грамматики (одиночные символы и скобки).
// Формат: _(Name, char) - TermID + bison-токен; участвует в symbolToID/tokenFromID.
// Все записи - терминалы грамматики (генерируют %token).
#define SYMBOL_TOKENS(_) \
    _(LPAREN, '(')       \
    _(RPAREN, ')')       \
    _(LBRACKET, '[')     \
    _(RBRACKET, ']')     \
    _(SEMICOLON, ';')    \
    _(COMMA, ',')        \
    _(DOT, '.')          \
    _(COLON, ':')        \
    _(EQ, '=')           \
    _(PLUS, '+')         \
    _(MINUS, '-')        \
    _(STAR, '*')         \
    _(SLASH, '/')        \
    _(PERCENT, '%')      \
    _(AMP, '&')          \
    _(PIPE, '|')         \
    _(CARET, '^')        \
    _(TILDE, '~')        \
    _(NOT, '!')          \
    _(OPTIONAL, '?')     \
    _(AT, '@')           \
    _(DOLLAR, '$')       \
    _(LT, '<')           \
    _(GT, '>')           \
    _(LBRACE, '{')       \
    _(RBRACE, '}')

enum class TermID : uint8_t {
    END = 0,
#define DEFINE_ENUM(name, ...) name,
    TERMS(DEFINE_ENUM) SYMBOL_TOKENS(DEFINE_ENUM)
#undef DEFINE_ENUM
};

inline const char* toString(TermID type) {
    switch (type) {
    case TermID::END:
        return "END";

#define DEFINE_CASE(name, ...) \
    case TermID::name:         \
        return #name;
        TERMS(DEFINE_CASE)
        SYMBOL_TOKENS(DEFINE_CASE)
#undef DEFINE_CASE
    default:
        return "UNKNOWN TYPE ";
    }
}

// Канонический глиф терминала-маркера передачи управления (единая точка маппинга
// TermID → глиф для лексера/диагностики/AST-текста). Вид передачи определяется TermID,
// а не текстом. Вызов с не-передаточным TermID - нарушение контракта.
inline const char* jumpMarkerGlyph(TermID id) {
    // Частичный предикат множества: неперечисленные TermID не являются передаточными маркерами.
    TRUST_PARTIAL_ENUM_SWITCH_BEGIN
    switch (id) {
    case TermID::TRANSFER:
        return "%|";
    case TermID::TRANSFER_RETHROW:
        return "%|%";
    case TermID::TRANSFER_BREAK:
        return "|>|";
    case TermID::TRANSFER_CONTINUE:
        return "|<|";
    default:
        assert(false && "jumpMarkerGlyph: term is not a control-transfer marker");
        return "";
    }
    TRUST_PARTIAL_ENUM_SWITCH_END
}

} // namespace trust
