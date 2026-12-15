#pragma once

// Контекстная валидность и представимость конструкций (R55/R62): пользовательски-выразимые
// условия диагностирует анализатор до HIR/кодогена. Обход типизированной AST на успешном прогоне
// семантики (`SemanticPassRunner::run`).

#include "ast/ast_nodes.hpp"

#include <vector>

namespace trust {

class Context;

/// Проверить контекстные/представимые условия (область/скоуп, типы-позиции, атрибуты/экспорт,
/// операции/вызовы, целевые требования).
void checkRepresentationConstraints(Context& ctx, const std::vector<AstNodePtr>& roots);

} // namespace trust
