#pragma once

// TermID-visitor конвертации Term -> AstNode.
// Единственный вход конвертации - класс TermToAstConverter (никаких свободных функций).
// Диспетчеризация - по TermID через dispatchTerm (X-макрос TERMS); класс узла для
// generic-узлов берётся из PARSER_TOKEN_KINDS (node_type_for_kind_t<Kind>).
// «Типовые» visit-методы генерируются из x-macro автоматически (TermVisitorDefault);
// здесь переопределяются только спец-термы (MODULE, CREATE_TYPE, CREATE_NAME, ARGUMENT),
// которые выполняют класс-селекцию узла. Раскладку детей строят сами терм-конструкторы
// узлов (категорийные ast_*.cpp, тот же ast_lib) через этот класс.

#include "ast/convert/term_visitor.hpp"
#include "ast/convert_services.hpp"

#include <memory>
#include <type_traits>
#include <vector>

namespace trust {

/// TermID-visitor конвертации Term -> AstNode (вход по TermID из TERMS).
class TermToAstConverter : public TermVisitorDefault {
  public:
    explicit TermToAstConverter(ConvertServices ctx)
    : m_ctx(ctx) {}

    template <class Ctx>
        requires(!std::is_same_v<std::remove_cvref_t<Ctx>, ConvertServices>)
    explicit TermToAstConverter(Ctx& ctx)
    : TermToAstConverter(makeConvertServices(ctx)) {}

    /// Преобразовать один Term в AstNode (рекурсивно). nullptr для null/END.
    AstNodePtr convert(const trust::TermPtr& term);

    /// Преобразовать детей Term (m_sequence, m_args, m_left, m_right) и добавить в out.
    void convertSeq(const trust::TermPtr& term, std::vector<AstNodePtr>& out);

    /// Рекурсивно развернуть SEQUENCE-термы (синтаксические контейнеры операторов/doc-bundle)
    /// в их детей; BLOCK-термы (пользовательские скоупы) и прочие - конвертировать как есть.
    /// Не позволяет вложенным SEQUENCE-термам стать лишними ScopeBlock-слоями.
    void flattenInto(const trust::TermPtr& term, std::vector<AstNodePtr>& out);

    /// Вход конвертации: вектор корневых узлов.
    static std::vector<AstNodePtr> termToAst(const trust::TermPtr& term, ConvertServices& ctx);

    template <class Ctx>
        requires(!std::is_same_v<std::remove_cvref_t<Ctx>, ConvertServices>)
    static std::vector<AstNodePtr> termToAst(const trust::TermPtr& term, Ctx& ctx) {
        ConvertServices services = makeConvertServices(ctx);
        return termToAst(term, services);
    }

  private:
    AstNodePtr visit_MODULE(const trust::TermPtr& term, ConvertServices& ctx) override;
    AstNodePtr visit_CREATE_NAME(const trust::TermPtr& term, ConvertServices&) override;
    /// `::=` тип-определение. RHS может быть forward-объявлением (нативного) класса
    /// (`Pair ::= %std::pair<T1,T2>{...};`): RHS-терм CLASS с m_left = ИМЯ (native/голое), а не
    /// type_class (`:Base`) пользовательского класса → right = ClassDecl; иначе generic.
    AstNodePtr visit_CREATE_TYPE(const trust::TermPtr& term, ConvertServices& ctx) override;
    /// `=` - ОПРЕДЕЛЕНИЕ ранее объявленного типа (`Rational = %trust::Rational { ... };`).
    /// RHS - native class/template или пользовательская record-форма; узел TypeDecl, отличие
    /// от `::=` - TermID оператора (семантика различает объявление и определение).
    AstNodePtr visit_TYPE_DEFINE(const trust::TermPtr& term, ConvertServices& ctx) override;
    /// `:A ::- T;` - ВТОРОЕ имя существующего типа (тот же TypeId): узел TypeDecl с кэшем
    /// `Binary::m_isTypeAlias`. RHS - тип либо импорт нативного класса (`Name ::- %cpp { }`).
    AstNodePtr visit_ALIAS_TYPE(const trust::TermPtr& term, ConvertServices& ctx) override;
    /// `f :- ns::g;` - АЛИАС ИМЕНИ: FuncDecl-узел с `aliasTarget()` (новая сущность не
    /// создаётся, C++-функция не эмитится). Цель — имя, введённое импортом.
    AstNodePtr visit_ALIAS_NAME(const trust::TermPtr& term, ConvertServices& ctx) override;
    /// `a, b = ... source;` - деструктуризация-присваивание (многоимённый LHS + `=`): построить
    /// DestructureDecl(m_isAssign=true); одиночный `a = expr` - обычный AssignOp (generic).
    AstNodePtr visit_ASSIGN(const trust::TermPtr& term, ConvertServices& ctx) override;
    /// `x :=: y` - swap двух переменных/ссылок → единый узел Binary(AssignOp) с оператором ":=":;
    /// семантика проверяет ссылочный контракт (typeBinaryResult), транспилятор эмитит std::swap.
    AstNodePtr visit_SWAP(const trust::TermPtr& term, ConvertServices& ctx) override;
    /// `-<числовой литерал>` — статическая отрицательная константа: свёртка в Literal с текстом
    /// `-<literal>` (иначе унарный минус даёт IIFE/проверку переполнения для константы).
    AstNodePtr visit_OP_MATH(const trust::TermPtr& term, ConvertServices& ctx) override;
    AstNodePtr visit_ARGUMENT(const trust::TermPtr& term, ConvertServices&) override;
    /// Набор допустимых типов `:A + :B` — `Sequence` (kind `TypeSet`) с членами `TypeSetMember`
    /// (знак в `m_left` терма-члена, тип в `m_type`).
    AstNodePtr visit_TYPE_SET(const trust::TermPtr& term, ConvertServices& ctx) override;
    /// `$*` (TermID::ARGS без аргументов) — системная ссылка на словарь аргументов (SystemRefExpr).
    AstNodePtr visit_ARGS(const trust::TermPtr& term, ConvertServices& ctx) override;
    /// `:$0` — значение рантайм-дескриптора текущего объекта (`typeid(*this)`).
    AstNodePtr visit_CONTEXT_TYPE_VALUE(const trust::TermPtr& term, ConvertServices& ctx) override;
    /// `:Type(...)`/`(...):Type` - единый узел DictLiteralNode с аннотацией типа (m_type);
    /// класс (кортеж/каст/конструктор) определяет анализатор по типу из реестра. `:Type` без
    /// аргументов - обычный тип (TypeName), делегирует в default.
    AstNodePtr visit_TYPE(const trust::TermPtr& term, ConvertServices& ctx) override;
    /// `"fmt"(args)` / `'fmt'(args)` - строка как формат-строка (правило `string: strtype call`):
    /// с аргументами → CallExpr(callee=Literal StrWChar|StrChar), без - обычный литерал.
    AstNodePtr visit_STRWCHAR(const trust::TermPtr& term, ConvertServices& ctx) override;
    AstNodePtr visit_STRTCHAR(const trust::TermPtr& term, ConvertServices& ctx) override;
    AstNodePtr visit_STRCHAR(const trust::TermPtr& term, ConvertServices& ctx) override;
    AstNodePtr visit_STRCHAR8(const trust::TermPtr& term, ConvertServices& ctx) override;
    AstNodePtr visit_STRCHAR16(const trust::TermPtr& term, ConvertServices& ctx) override;
    AstNodePtr visit_STRCHAR32(const trust::TermPtr& term, ConvertServices& ctx) override;
    /// `(...)` - литерал словаря → Sequence(DictLiteral). Элементы строятся из канонических пар
    /// (name, term) грамматики `args` (argName из parser.y) и нормализуются к ЕДИНОЙ форме
    /// Binary(AssignOp): left=Ident-метка (или пустой), right=значение.
    AstNodePtr visit_DICT(const trust::TermPtr& term, ConvertServices&) override;
    /// `[1,2,3,]` / `[1,2,3,]:Int32` - литерал массива → DictLiteralNode(kind=ArrayInit).
    /// Аннотация `]:Type` сохраняется в m_type; элементы - из канонических пар (как visit_DICT).
    AstNodePtr visit_TENSOR(const trust::TermPtr& term, ConvertServices& ctx) override;
    AstNodePtr visit_INDEX(const trust::TermPtr& term, ConvertServices& ctx) override;
    /// `start..stop[..step]` - литерал диапазона → RangeExpr. Помимо generic-построения (m_body из
    /// m_args), переносит явные аннотации типа операндов (`start:Type`, `stop:Type`) из m_type
    /// терма-операнда в RangeExpr::operandTypes (для учёта в analyzeRangeExpr, напр. `0..100:Rational`).
    AstNodePtr visit_RANGE(const trust::TermPtr& term, ConvertServices& ctx) override;

    /// `&` в позиции типа (`x : &!Int32`/`&*Int32`/`&?Int32`): RefMakeExpr + `m_sigilKind`
    /// из маркера.
    AstNodePtr visit_OPERATOR_PTR(const trust::TermPtr& term, ConvertServices& ctx) override;

    /// `*`/`*^` → RefTakeExpr с ЕДИНСТВЕННЫМ операндом (m_right).
    AstNodePtr visit_TAKE(const trust::TermPtr& term, ConvertServices& ctx) override;

    /// Немедленный вызов лямбды `( lambda )(args)` (TermID::LAMBDA_CALL): callee - не идентификатор,
    /// а лямбда-терм (m_left), поэтому generic-путь (callee=IdentName) не подходит. Аргументы - m_args.
    AstNodePtr visit_LAMBDA_CALL(const trust::TermPtr& term, ConvertServices& ctx) override;

    /// `SYSTEM_NAME call` (`fields`(x)`): системное имя в call-позиции — вызов встроенного
    /// рефлектора. Callee канонизируется в reserved-форму (`_name_of_`), чтобы обычный
    /// call-путь не путал пользовательскую `fields(...)` с рефлектором. Без вызова — узел
    /// `SystemName` (аргумент-символ `funcname(`==`)`).
    AstNodePtr visit_SYSTEM_NAME(const trust::TermPtr& term, ConvertServices& ctx) override;

    /// `&`/`&!`/`&*`/`&?` (умные маркеры) → RefMakeExpr (см. TermVisitorDefault).
    /// `*`/`*^` → RefTakeExpr (см. TermVisitorDefault).

    /// Блок перехвата `{| ... |}` (BLOCK_TRY) → TryCatchStmt (Sequence). НЕ ScopeBlock
    /// (как обычный { ... }).
    AstNodePtr visit_BLOCK_TRY(const trust::TermPtr& term, ConvertServices& ctx) override;

    ConvertServices m_ctx;
};

/// Сконвертировать один Term (nullptr для null/END) через свежий конвертер.
AstNodePtr convertChild(ConvertServices& ctx, const trust::TermPtr& term);

/// Сконвертировать детей Term (m_sequence, m_args, m_left, m_right) и добавить в out.
void convertChildren(ConvertServices& ctx, const trust::TermPtr& term, std::vector<AstNodePtr>& out);

/// Перенести атрибуты `@[...@]`/`?` с терма в готовый узел (единая точка для ручных
/// терм-конструкторов, которые обходят `convert()`, напр. параметры FuncDecl).
void attachTermAttrs(ConvertServices& ctx, const trust::TermPtr& term, AstNodePtr& node);

/// Сконвертировать тело модуля в out: SEQUENCE-терм (контейнер тела модуля) разворачивается
/// в своих детей (ScopeBlock-обёртка НЕ создаётся - модуль сам является глобальным скоупом),
/// а пользовательские `{ ... }` (BLOCK-термы) сохраняются как ScopeBlock-узлы. Иначе блок
/// верхнего уровня неотличим от контейнера тела модуля и его граница теряется.
void convertModuleBody(ConvertServices& ctx, const trust::TermPtr& term, std::vector<AstNodePtr>& out);

/// Распространить scope-атрибут `@[cpp_std(...)@]` (перед областью имён/блоком) на объявления тела,
/// не имеющие собственного атрибута (локальный приоритет). ОБЯЗАТЕЛЬНА после `convertModuleBody` в
/// ЛЮБОМ пути конверсии Term→AST (иначе scope-level `@[cpp_std@]` не действует на объявления модуля).
void propagateScopeStdAttributes(ConvertServices& ctx, std::vector<AstNodePtr>& body);

template <class Ctx>
    requires(!std::is_same_v<std::remove_cvref_t<Ctx>, ConvertServices>)
AstNodePtr convertChild(Ctx& ctx, const trust::TermPtr& term) {
    ConvertServices services = makeConvertServices(ctx);
    return convertChild(services, term);
}

template <class Ctx>
    requires(!std::is_same_v<std::remove_cvref_t<Ctx>, ConvertServices>)
void convertChildren(Ctx& ctx, const trust::TermPtr& term, std::vector<AstNodePtr>& out) {
    ConvertServices services = makeConvertServices(ctx);
    convertChildren(services, term, out);
}

template <class Ctx>
    requires(!std::is_same_v<std::remove_cvref_t<Ctx>, ConvertServices>)
void convertModuleBody(Ctx& ctx, const trust::TermPtr& term, std::vector<AstNodePtr>& out) {
    ConvertServices services = makeConvertServices(ctx);
    convertModuleBody(services, term, out);
}

} // namespace trust
