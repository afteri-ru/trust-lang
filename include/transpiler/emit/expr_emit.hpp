#pragma once

// Компонент кодогенерации: ExprEmitter. Разделяет CppEmitContext с драйвером CppTranspiler;
// рекурсия/вызовы других компонентов идут через драйвер (friend).

#include "transpiler/emit/emit_ctx.hpp"
#include "ast/ast_nodes.hpp"
#include "location/location.hpp"
#include "types/type_id.hpp"
#include "target/runtime_symbols.hpp"
#include "types/intrinsics.hpp"
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace trust {

class CppTranspiler;

class ExprEmitter {
  public:
    explicit ExprEmitter(CppEmitContext& ectx, CppTranspiler& driver)
    : m_ectx(ectx)
    , m_driver(driver) {}
    void emitBinaryOpRaw(const Binary& binary_node);
    void emitBinaryOperand(const AstNodeBase* operand, TypeId operandType, TypeId castType);
    void emitBinaryStmtOrExpr(const Binary& binary_node);
    /// Оператор сравнения типов (<~ / ~~ / ~~~): статическая свёртка → true/false.
    void emitTypeCheckOp(const Binary& n);
    void visit_Attr(const Sequence&);
    void visit_ArgNode(const ArgNode&);
    void visit_AssignOp(const Binary& n);
    void visit_AppendStmt(const Binary& n);
    void visit_MathOp(const Binary& n);
    void visit_IncDecOp(const Binary& n);
    void visit_BitwiseOp(const Binary& n);
    void visit_CompareOp(const Binary& n);
    void visit_LogicalOp(const Binary& n);
    bool emitDictElementAccess(const Binary& n);
    void visit_MemberAccess(const Binary& n);
    /// `<typeCpp>::<memberCpp>` (+ `(args)` при вызове): единая точка тип-уровневого доступа
    /// к члену (enum/variant/статический член нативного класса).
    void emitTypeQualifiedMember(const std::string& typeCpp, std::string memberCpp, const CallExpr* call);
    /// Статический член нативного класса: C++-имя владельца (с типовыми аргументами) и его
    /// `@[include]` (on-use) по факту `m_nativeOwner` объявления-цели.
    void emitNativeStaticMember(TypeId owner, std::string_view trustName);
    void visit_ArrayAccess(const Binary& n);
    void emitTupleElementAccess(const Binary& n);
    void visit_IntLiteral(const Literal& n);
    void visit_RationalLiteral(const Literal& n);
    void visit_StrChar(const Literal& n);
    void visit_StrWide(const Literal& n);
    void visit_FloatLiteral(const Literal& n);
    void visit_ContextMacro(const ContextMacro&);
    void visit_EmbedExpr(const RawText& n);
    void visit_Document(const RawText& n);
    void visit_Ident(const IdentName& n);
    void visit_AwaitExpr(const AwaitExpr& n);
    void visit_TypeName(const IdentType& n);
    void visit_CallExpr(const CallExpr& n);
    void emitFormatCall(const CallExpr& n);
    void visit_VarRef(const AstNodeAttr&);
    void visit_ArrayInit(const DictLiteralNode& n);
    void emitArrayLiteral(const DictLiteralNode& n, QualType arrayType);
    void emitTensorLiteral(const DictLiteralNode& n, QualType tensorType);
    void visit_DictLiteral(const DictLiteralNode& n);
    void visit_Tuple(const DictLiteralNode& n);
    void visit_RangeExpr(const RangeExpr& node);
    void emitDictLiteralBody(const DictLiteralNode& n);
    void emitTypedConstruction(const DictLiteralNode& n);
    void emitTypedDictValue(const AstNodeBase* valueNode, QualType state);
    void visit_RefMakeExpr(const RefMakeExpr&);
    void visit_RefTakeExpr(const RefTakeExpr&);
    void visit_RefLockExpr(const Sequence&);
    void visit_RefLockDeref(const Sequence&);
    void visit_Ellipsis(const Sequence&);
    void visit_Filling(const Sequence&);
    /// ЕДИНАЯ эмиссия аргументов вызова (функции И метода) - включая закрывающую ')'. Семейство
    /// многоточия (`... expr ...`/`...`) раскрыто (МАТЕРИАЛИЗОВАНО) семантикой, поэтому кодоген
    /// видит обычный список аргументов. Одна реализация для visit_CallExpr и вызовов методов.
    void emitCallArgs(const CallExpr& call);
    /// Значения аргументов вызова через ", " (без открывающей/закрывающей скобок).
    /// Единая точка для обычных вызовов и конструкторов (native/record template).
    void emitCallArgValues(const CallExpr& call);
    /// Вызов `callee(args)` с опциональной защитой стека: `(guard(), callee(args))`.
    void emitGuardedCall(const std::optional<std::string>& guard, std::string_view callee, const CallExpr& n);
    /// Значения-элементы контейнера через ", " (пустые пропускаются).
    void emitCommaSeparatedExprs(const std::vector<const AstNodeBase*>& values);
    void emitIntrinsic(IntrinsicId id, const CallExpr& call);

    /// Перегруженный пользовательский оператор: explicit-форма с приведением операндов к
    /// объявленным типам параметров. Выбор сделан СЕМАНТИКОЙ; кодоген только связывает сигнатуру.
    void emitOperatorDispatch(const Binary& binary_node);
    void emitCastOperand(const AstNodeBase* operand, TypeId paramType);
    /// Печатает аргументы вызова с приведениями, материализованными СЕМАНТИКОЙ
    /// (`CallExpr::argCasts`); сигнатура здесь не читается.
    void emitCastCallArgs(const CallExpr& call);
    /// Аргументы вызова с приведениями по `argCasts` (если семантика их материализовала для всех
    /// аргументов), иначе — простые значения.
    void emitCallArgsWithCasts(const CallExpr& call);

  private:
    /// True, если для этого бинарного узла активна детекция целочисленного переполнения:
    /// поведенческий флаг -foverflow-check включён И семантика пометила узел как контролируемую
    /// знаковую машинную арифметику (Binary::m_overflowCheck == true). Узел вне класса
    /// (isOverflowCheckableOp == false) или признак false (unsigned wrap, BigInteger/Rational,
    /// не-целые) - проверка не ставится. Классификацию владеет СЕМАНТИКА;
    /// кодоген группы типов не определяет. Диапазон - тип ПРИЁМНИКА: value-позиция ->
    /// commonType, составное присваивание -> тип ячейки (``&lhs``).
    bool overflowCheckArith(const Binary& binary_node);

    /// Эмитит проверяемую арифметику (+,-,*,+=,-=,*=) с детекцией переполнения через
    /// встроенный __builtin_*_overflow: value-позиция (+,-,*) - лямбда-IIFE с локальной
    /// T __r; составное присваивание (приёмник-адрес = lhs) - __builtin_*_overflow(lhs,rhs,&lhs)
    /// ? throw : lhs (без лямбды/временных). На переполнение - throw trust::OutcomeMinus.
    void emitCheckedArith(const Binary& binary_node);

    /// Защищённое целочисленное деление (`//` / `//=`): проверки деления на ноль и INT64_MIN/-1.
    void emitCheckedDiv(const Binary& binary_node, bool compoundAssign);

    /// Эмитит инкремент/декремент (`++x`/`x++`/`--x`/`x--`): префикс -> новое значение
    /// (`x += 1`/`x -= 1`), постфикс -> старое (материализуется низкоуровневой C++-лямбдой).
    /// Контроль переполнения (±1) - как у +=/-= (Binary::m_overflowCheck).
    void emitIncDec(const Binary& binary_node);

    /// Вставка проверки свободного места на стеке ПЕРЕД вызовом функции, помеченной атрибутом
    /// @[stack_check@] (режим --stack-check != off). Возвращает C++-вызов
    /// проверки (напр. "trust::stack_check::check_stack_limit()"); `std::nullopt` — функция не
    /// защищена либо режим off (пустая строка сентинелом отсутствия не является, R9).
    /// Вызов оборачивается в comma-выражение `(check(), call)` в visit_CallExpr. Резолвит callee
    /// по накопленному при эмиссии реестру объявлений (`CppEmitContext::m_declFacts.stackCheck`).
    std::optional<std::string> stackCheckExpr(const CallExpr& n);

    /// Обработка ОТДЕЛЬНЫХ функций контроля стека (`%stack_check`, `%stack_check_limit`, `%set_reserve`,
    /// `%set_reserve_functions`) - явных вызовов в коде (в отличие от атрибутов, которые вставляются
    /// автоматически перед каждым вызовом помеченной функции). Возвращает true, если вызов обработан.
    bool handleStackCheckNative(const CallExpr& n);

    /// trust_stack_check_set_limit(f1, f2, ...) -> set_limit({адреса}) для m_stack_limit.
    void emitSetLimitFunctions(const CallExpr& n);

    CppEmitContext& m_ectx;
    CppTranspiler& m_driver;
    /// Счётчик синтетических временных `x :=: _` (уникальные имена в пределах компиляции).
    uint32_t m_discardCounter = 0;
};

} // namespace trust
