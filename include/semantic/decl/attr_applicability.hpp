#pragma once

// Единая матрица применимости C++-атрибутов объявлений (ISO/GNU + языковые квалификаторы).
// Один владелец факта «атрибут × носитель»: анализаторы сообщают только вид носителя,
// проверки и тексты диагностик живут здесь. Аргументы (reason/visibility/aligned/section)
// валидируются тоже здесь, поэтому неверные значения не доходят до кодогена.

#include "attrs/attr_builtin.hpp"
#include <initializer_list>
#include <optional>
#include <string_view>

namespace trust {

class AstNodeAttr;
class AstNodeBase;
class Context;
class AttrPool;

namespace semantic {

using AttrCarrier = ::trust::AttrCarrier;

/// Атрибут, допустимый на ОБЛАСТИ имён и применяемый ко всем её объявлениям: C++-интеграция
/// (`@[include@]`/`@[link@]`) и требование стандарта (`@[cpp_std@]`, распространяется на объявления).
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

/// Метод объявляет виртуальность: `@[virtual@]`/`@[override@]`/`@[final@]` (любой из них делает
/// метод виртуальным). ЕДИНЫЙ предикат для регистрации в MethodTable, проверок полиморфизма и
/// проходов эффектов — перечень атрибутов не дублируется у потребителей ([fact.owner]/[fact.single-derivation]).
[[nodiscard]] bool methodDeclaresVirtual(const AttrPool& attrs, const AstNodeAttr& node);

} // namespace semantic
} // namespace trust