#pragma once

// Типизатор бинарных узлов (арифметика/сравнения/присваивания/swap, append, ++/--,
// операторы сравнения типов). Выделен из ExprTyper как самостоятельная зона ответственности.

#include "types/type_read.hpp"
#include "semantic/typer/typer_base.hpp"

#include <span>

namespace trust {

class Binary;
class TypeSystem;
class ContainerTyper;

/// Есть ли у типа логическое значение (Bool либо определённая конверсия к bool: число/символ/
/// строка/Optional/`:Any`/пользовательский `Bool`). ЕДИНАЯ классификация с `!x`; потребители
/// (условия `if`/`while`/`do-while`) при `false` обязаны выдать ошибку.
[[nodiscard]] bool hasLogicalValue(AnalysisContext& actx, TypeId type);

class BinaryTyper : public TyperBase {
  public:
    BinaryTyper(AnalysisContext& actx, NameResolutionPass& core, ContainerTyper& container)
    : TyperBase(actx, core)
    , m_container(container) {}

    void typeAppendStmt(Binary& b);
    void typeBinaryNode(Binary& b);

  private:
    /// Унарный минус (`-x`): продвижение типа операнда + флаг переполнения.
    TypeId typeUnaryMinus(Binary& b);
    /// Унарный плюс (`+x`): промоушен/тождество числового операнда; пользовательский `_pos_`.
    TypeId typeUnaryPlus(Binary& b);
    /// Логическое отрицание `!x`: операнд обязан быть Bool, результат Bool.
    TypeId typeLogicalNot(Binary& b);
    /// Поразрядное отрицание `.~.x` (унарный префикс): операнд обязан быть целым, результат - продвинутый тип.
    TypeId typeBitNot(Binary& b);
    /// `&&`/`||`: оба операнда обязаны быть Bool, результат Bool.
    TypeId typeLogicalBinary(Binary& b, TypeId lt, TypeId rt);
    /// `++`/`--` (унарные): пользовательский operator++/-- либо numeric-проверки и ±1 overflow.
    TypeId typeIncDec(Binary& b);
    /// Swap `a :=: b` / `var :=: _`: проверка совместимости и тип результата (lt).
    TypeId typeSwap(Binary& b, TypeId lt, TypeId rt, const TypeReadModel& reg);
    TypeId typeBinaryResult(Binary& b);
    /// Объявленный пользовательский оператор (сравнение/арифметика/битовый/унарный/составное
    /// присваивание) для record/native class: единственная точка применения к узлу. `operands` — в
    /// исходном порядке (получатель первый); `symbol` — trust-глиф (арность выводится из размера).
    TypeId typeUserOperator(Binary& b, std::span<const TypeId> operands, std::string_view symbol);
    /// Тензорная арифметика/присваивание; вызывается только при тензорном операнде.
    TypeId typeTensorBinary(Binary& b, TypeId lt, TypeId rt, const TypeReadModel& reg);
    /// Встроенные операторы строкового типа: `+`/`+=` (конкатенация), `*`/`*=` (повторение).
    TypeId typeStringBinary(Binary& b, TypeId lt, TypeId rt);
    TypeId typeCheckBinaryResult(Binary& b, TypeId lt, TypeId rt);
    /// Coalescing `a ?? b`: левый — `Optional<T>`, результат — значение `T` (правый — значение-по-умолчанию).
    TypeId typeCoalesce(Binary& b, TypeId lt, TypeId rt);
    /// Динамический каст `~>`/`~>?`: результат — тип-цель; `:Any`→runtime, статический подтип→элизия.
    TypeId typeCastBinaryResult(Binary& b, TypeId lt, TypeId rt);
    void checkDoubleCapture(const Binary& b);

    ContainerTyper& m_container;
};

} // namespace trust
