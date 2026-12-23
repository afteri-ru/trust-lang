#pragma once

// Семантический гейт реализаций builtin-типов: ДО HIR/кодогена проверяет, что каждый
// использованный builtin-тип без собственной C++-репрезентации (интринсик) имеет загруженную
// реализацию (`=`-определение из `.src`). Имена stdlib-модулей компилятору НЕ известны,
// поэтому диагностика их не называет. Ошибки — обычная пользовательская диагностика (Error),
// поэтому после них pipeline не переходит к кодогенерации.

#include "location/location.hpp"
#include "ast/ast_nodes.hpp"
#include "types/type_id.hpp"
#include "types/type_read.hpp"

#include <set>
#include <vector>

namespace trust {

class Context;
class AstNodeBase;

/// Проверить provider-контракт на типизированной AST.
/// Возвращает true, если ошибок нет; иначе диагностики уже выданы.
[[nodiscard]] bool verifyBuiltinProviders(Context& ctx, const TypeReadModel& types, const std::vector<AstNodePtr>& roots);

/// Собрать в `out` все типы, реально встречающиеся в типизированной AST/HIR (транзитивно по
/// type-полям узлов и type-детям `TypeData`). Диагностик не выдаёт — read-model для гейта
/// публикации объявлений (провайдер-гейт на уровне эмиссии, [fact.owner]). Виден потребителям через
/// umbrella `semantic/analysis_api.hpp`.
void collectTypesInAst(const TypeReadModel& types, const std::vector<AstNodePtr>& roots, std::set<TypeId>& out);

} // namespace trust