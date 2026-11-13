#pragma once

// Разрешение встроенных рефлекторов (`__name__(...)`) — ЕДИНСТВЕННЫЙ путь вычисления:
// вызов заменяется материализованным значением (`Literal`/`DictLiteralNode`/`ArrayInit`) либо
// `ErrorExpr`; факты читаются у владельцев (`TypeStore`/`AttrPool`/`Symbol`, R1).
//
// Аргументы классифицируются ДО типизации детей: `IdentType` (сигил ':') — тип, иначе значение
// (иначе `:T` в позиции значения был бы принят за конструктор).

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