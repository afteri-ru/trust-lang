#pragma once

// Типизатор ссылочных выражений: `& expr` (borrow), `*ref`/`*^ref` (take),
// нативные `%&`/`%*`. Выделен из ExprTyper как отдельная зона ответственности.

#include "semantic/typer/typer_base.hpp"

namespace trust {

class RefTyper : public TyperBase {
  public:
    RefTyper(AnalysisContext& actx, NameResolutionPass& core)
    : TyperBase(actx, core) {}

    /// `expectedType` — целевой тип выражения (для вывода типовых аргументов `&generic`).
    void typeRefExpr(AstNodeBase* node, TypeId expectedType = INVALID_TYPE_ID);
};

} // namespace trust
