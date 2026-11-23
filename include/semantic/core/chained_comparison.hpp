#pragma once

// ПРЕ-СЕМАНТИЧЕСКИЙ проход «chained comparison»: `a < b < c` переписывается в
// `a < T && T < c`, где T — синтетическая временная со значением среднего операнда (вычисляется
// ОДИН раз, порядок — left-to-right, как в Python; short-circuit сохраняется). Проход выполняется
// SemanticPassRunner ДО core.run, потому что временная проходит обычную семантическую типизацию.
// Ограничение: цепочка в условии цикла (`while`/`do-while`) переоценивается на каждой итерации —
// вынести средний операнд в отдельную переменную до цикла значило бы изменить семантику, поэтому
// такой случай диагностируется (в остальных контекстах временная поднимается в тот же список
// операторов и создаётся заново на каждом исполнении этого списка).

#include "ast/ast_nodes.hpp"

#include <vector>

namespace trust {

class Context;

/// Контекст прохода: владелец диагностик и счётчик временных `trust_cmp_N`.
struct ChainComparisonContext {
    Context* ctx = nullptr; ///< nullptr - без диагностики (unit/ручные узлы)
    int counter = 0;
};

/// Переписывает список операторов (рекурсивно по вложенным телам).
void rewriteChainedComparison(std::vector<AstNodePtr>& body, ChainComparisonContext& ctx);

} // namespace trust