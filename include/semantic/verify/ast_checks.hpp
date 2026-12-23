#pragma once

// Семантические пост-проверки типизированной AST ([diag.layer-matches-check]: слой по природе проверки). Выдаются
// до HIR/кодогена; `reportUnhandledAttributes` вызывается также в parse-only режиме из pipeline.

#include "ast/ast_nodes.hpp"

#include <vector>

namespace trust {

class Context;

/// Проверяет, что у каждого атрибута установлен признак обработки анализатором или
/// кодогенератором; иначе выдаёт -Wunhandled-attr на severity из опций.
void reportUnhandledAttributes(Context& ctx, const std::vector<AstNodePtr>& roots);

/// Проверяет операнды возбуждения (`%| x |%`) и пустую неименованную передачу
/// (-Wthrow-not-exception / -Wempty-throw).
void reportThrowNotException(Context& ctx, const std::vector<AstNodePtr>& roots);

/// Проверки индексации `[]` (-Wunchecked-ptr-index, -Wfloat-index).
void reportIndexTypeWarnings(Context& ctx, const std::vector<AstNodePtr>& roots);

} // namespace trust
