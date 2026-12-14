#pragma once

// Единая матрица применимости C++-атрибутов объявлений (ISO/GNU + языковые квалификаторы).
// Один владелец факта «атрибут × носитель»: анализаторы сообщают только вид носителя,
// проверки и тексты диагностик живут здесь. Аргументы (reason/visibility/aligned/section)
// валидируются тоже здесь, поэтому неверные значения не доходят до кодогена.

#include <initializer_list>
#include <optional>
#include <string_view>

namespace trust {

class AstNodeBase;
class Context;
class AttrPool;

namespace semantic {

/// Носитель атрибута. Частично совпадает с видом AST-узла, но различает позиции,
/// которые для применимости существенны (поле vs переменная, метод vs функция,
/// объявление типа vs тип-алиас/синоним без C++-сущности).
enum class AttrCarrier {
    Variable,                        ///< переменная уровня модуля/namespace
    LocalVariable,                   ///< переменная тела функции (автоматическая, нет non-local storage)
    Field,                           ///< нестатическое поле record/class
    StaticMember,                    ///< статический член типа
    Parameter,                       ///< параметр функции/метода
    ReturnType,                      ///< тип возврата функции
    Function,                        ///< свободная функция
    Method,                          ///< метод типа
    BaseClass,                       ///< база класса в списке наследования (носитель `@[virtual]`)
    FunctionAlias,                   ///< алиас имени (`:-`); C++-декларации не порождает
    NativeImport,                    ///< нативный импорт функции (`:= %cpp ...`); C++-декларация из заголовка
    Type,                            ///< record/enum/variant/нативный класс (есть C++-декларация)
    TypeAlias,                       ///< `::=` номинальный тип (эмитится как `using`)
    TypeSynonym,                     ///< `::-` / именованный набор (C++-сущности нет)
    TypeUsage,                       ///< тип-использование (аннотация переменной/параметра)
    NativeMember,                    ///< член нативного класса-интерфейса (C++-декларации нет)
    EnumMember,                      ///< член `:Enum`/`:Variant` (static const член генерируемого struct)
    DestructureNonDeclarationTarget, ///< цель деструктуризации без объявления (skip `_`, `=`, rest-мутация)
    LiteralElement,                  ///< элемент литерала словаря/массива (не объявление)
    LambdaCapture,                   ///< захват лямбды `[x]` (не C++-декларация с атрибутами)
    IfStatement,                     ///< `if`
    Statement,                       ///< прочие операторы (likely/unlikely неприменимы)
};

/// Атрибут, допустимый на ОБЛАСТИ имён и применяемый ко всем её объявлениям: C++-интеграция
/// (`@[include]`/`@[link]`) и требование стандарта (`@[cpp_std]`, распространяется на объявления).
/// Прочие атрибуты описывают конкретное объявление и на области запрещены.
[[nodiscard]] bool isScopeLevelAttribute(std::string_view name) noexcept;

/// Проверка атрибутов namespace-области: допускаются только `isScopeLevelAttribute`;
/// на не-namespace блоке (`label { ... }`) запрещены и они — указывать зависимости нужно перед
/// `ns:: { ... }`. Прочие атрибуты на области — ошибка (не тихий игнор), один раз на атрибут.
void checkScopeAttributes(Context& ctx, const AstNodeBase& scopeNode, bool namespaceScope);

/// Имя носителя для диагностики (с артиклем: "a variable declaration" и т.п.).
[[nodiscard]] const char* attrCarrierName(AttrCarrier carrier) noexcept;

/// Проверяет применимость и аргументы C++-атрибутов (ISO/GNU и языковых квалификаторов) у
/// набора носителей одной позиции (тип-объявление может нести атрибут на Binary/имени/RHS).
/// Диагностика выдаётся ОДИН раз на атрибут. Ошибки не прерывают анализ.
void checkAttrApplicability(Context& ctx, std::initializer_list<const AstNodeBase*> carriers, AttrCarrier carrier);

/// Имя функционального атрибута (`func_const`/`func_pure`/`noexcept`/`noreturn`/`willreturn`) на узле:
/// единственный перечень этих атрибутов (function_attrs и проверка лямбды используют его).
[[nodiscard]] std::optional<std::string_view> functionalAttributeOf(const AttrPool& pool, const AstNodeBase& node);

/// Функциональные атрибуты применимы ТОЛЬКО к именованной функции/методу: для лямбды/захвата/
/// переменной/параметра/типа — явная диагностика (не «тихо терять» атрибут).
void checkFunctionalAttributeCarrier(Context& ctx, const AstNodeBase& node);

} // namespace semantic
} // namespace trust