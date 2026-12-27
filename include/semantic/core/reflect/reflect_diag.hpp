#pragma once

// Диагностические метки и запись ошибок контракта рефлектора.
// ЕДИНАЯ точка текста метки (`compiler builtin '<имя>'`) и замены узла на `ErrorExpr` ([fact.owner]):
// второй записи «как называть рефлектор в диагностике» нет.

#include "ast/ast_nodes.hpp"
#include "semantic/core/reflect_expander.hpp"
#include "semantic/diag.hpp"
#include "types/reflect.hpp"

#include <string>

namespace trust {

class AnalysisContext;

namespace reflect_internal {

/// Метка рефлектора без хвостового пробела: `compiler builtin '<имя>'`.
[[nodiscard]] std::string builtinDiagLabel(reflect::ReflectId id);

/// Префикс диагностики с хвостовым пробелом: `compiler builtin '<имя>' <деталь>`.
[[nodiscard]] std::string builtinDiagPrefix(reflect::ReflectId id);

/// Имя рефлектора в кавычках: `'<имя>'` — единая запись в текстах диагностик.
[[nodiscard]] std::string quotedBuiltinName(reflect::ReflectId id);

/// Ошибка контракта рефлектора: диагностика + ErrorExpr (каскад «undefined name» не выдаётся).
[[nodiscard]] ReflectExpandResult fail(AnalysisContext& actx, AstNodePtr& node, semantic::DiagId id, std::string message);

/// Значение уже выдало диагностику при типизации: заменяем узел без второй диагностики.
[[nodiscard]] ReflectExpandResult failSilent(AstNodePtr& node);

} // namespace reflect_internal
} // namespace trust
