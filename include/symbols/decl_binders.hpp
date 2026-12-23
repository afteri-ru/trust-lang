#pragma once

// Binder-контекст объявления (позиционная C++-идентичность FunctionIdentity). Единственный
// экстрактор: используется и SymbolTable (per-overload forward/definition), и semantic
// (addMethod/hasOwnMethodSignature). Не зависит от semantic/fn_identity-registry.

#include "ast/ast_nodes.hpp"
#include "ast/declaration_ids.hpp"
#include "types/call.hpp"

#include <optional>
#include <string>
#include <vector>

namespace trust {

[[nodiscard]] inline TemplateBinders bindersOf(const std::optional<std::vector<AstNodePtr>>& params) {
    TemplateBinders out;
    if (!params) {
        return out;
    }
    out.reserve(params->size());
    for (const auto& p : *params) {
        if (!p || !p->is<TemplateParam>()) {
            continue;
        }
        const auto& a = static_cast<const TemplateParam&>(*p);
        out.push_back(TemplateBinder{std::string(a.text()), a.isTypePack});
    }
    return out;
}

[[nodiscard]] inline TemplateBinders bindersOf(const FuncDecl& f) {
    return bindersOf(f.m_templateParams);
}

/// Binder'ы узла объявления (пусто для не-функций).
[[nodiscard]] inline TemplateBinders bindersOfDecl(const AstNodeBase* decl) {
    if (decl == nullptr || !decl->is<FuncDecl>()) {
        return {};
    }
    return bindersOf(*decl->as<FuncDecl>());
}

/// ЕДИНЫЙ конструктор записи `CallableOverload` по объявлению-узлу ([call.single-entity-and-axes]): идентичность
/// (`DeclId`), сигнатура, метаданные вызова и признаки объявления (binder-контекст, нативность,
/// forward) в одной точке — потребители не разбирают AST-узел повторно.
[[nodiscard]] inline CallableOverload callableOverloadOfDecl(const AstNodeBase* decl, TypeId signature, CallableParamInfo params,
                                                             std::string_view namespacePath = {}) {
    CallableOverload out;
    out.signature = signature;
    out.params = std::move(params);
    out.decl = decl != nullptr ? declarationIdOf(*decl) : DeclId{};
    out.binders = bindersOfDecl(decl);
    out.namespacePath = namespacePath;
    if (decl != nullptr && decl->is<FuncDecl>()) {
        out.nativeCpp = decl->as<FuncDecl>()->bindsNativeCpp();
        out.forwardDeclared = decl->as<FuncDecl>()->isForwardDeclaration();
    }
    return out;
}

} // namespace trust
