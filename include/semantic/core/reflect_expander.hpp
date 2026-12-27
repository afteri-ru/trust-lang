#pragma once

// Разрешение встроенных рефлекторов (`_name_(...)`) — ЕДИНСТВЕННЫЙ путь вычисления:
// вызов заменяется материализованным значением (`Literal`/`DictLiteralNode`/`ArrayInit`) либо
// `ErrorExpr`; факты читаются у владельцев (`TypeStore`/`AttrPool`/`Symbol`/`DeclNodeIndex`, [fact.owner]).
//
// Модель — «хэндл сущности» (аналог C++26 `std::meta::info`): хэндл-выражения (`type_of_`/`decl_of_`/
// `member_of_`) задают СУЩНОСТЬ (тип/объявление/член), а запросы (`name_of_`/`annotations_of_`/…)
// единообразно к ней применяются. Хэндл не существует в рантайме — он ОБЯЗАН быть аргументом запроса
// (самостоятельное `member_of_`/`decl_of_` — ошибка).

#include "ast/ast_nodes.hpp"

#include <cstdint>

namespace trust {

class AnalysisContext;
class NameResolutionPass;

enum class ReflectExpandResult : std::uint8_t {
    kNotReflect, ///< callee — не встроенный рефлектор: обычный вызов
    kReplaced,   ///< узел заменён значением; вызывающий обязан типизировать замену
    kFailed,     ///< ошибка контракта; узел заменён ErrorExpr (диагностика выдана либо уже была)
};

/// Распознать и развернуть встроенный рефлектор в `call_node`.
[[nodiscard]] ReflectExpandResult expandReflectCall(AnalysisContext& actx, NameResolutionPass& core, AstNodePtr& call_node);

} // namespace trust