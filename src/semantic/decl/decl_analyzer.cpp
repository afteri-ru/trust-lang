// Фасад анализа объявлений: делегирование профильным анализаторам.
#include "semantic/decl/decl_analyzer.hpp"
#include "semantic/decl/var_decl_analyzer.hpp"
#include "semantic/decl/func_decl_analyzer.hpp"
#include "semantic/decl/destructure_analyzer.hpp"
#include "semantic/core/name_resolution.hpp"
#include "ast/ast_nodes.hpp"

namespace trust {

DeclAnalyzer::DeclAnalyzer(AnalysisContext& actx, NameResolutionPass& core)
: m_actx(actx)
, m_core(core)
, m_var(std::make_unique<VarDeclAnalyzer>(actx, core))
, m_func(std::make_unique<FuncDeclAnalyzer>(actx, core))
, m_destructure(std::make_unique<DestructureAnalyzer>(actx, core)) {
}

DeclAnalyzer::~DeclAnalyzer() = default;

void DeclAnalyzer::analyzeVarDecl(VarDecl& var_node) {
    m_var->analyzeVarDecl(var_node);
}
void DeclAnalyzer::analyzeFuncDecl(FuncDecl& func_node) {
    m_func->analyzeFuncDecl(func_node);
}
void DeclAnalyzer::validateFuncDefaults(const FuncDecl& func_node) {
    m_func->validateFuncDefaults(func_node);
}
void DeclAnalyzer::analyzeCallableDefaults(FuncDecl& func_node) {
    if (!func_node.m_params) {
        return;
    }
    bool anyDefault = false;
    for (const auto& p : *func_node.m_params) {
        if (p && p->is<Parameter>() && p->as<Parameter>()->m_value != nullptr) {
            anyDefault = true;
            break;
        }
    }
    if (!anyDefault) {
        return;
    }
    m_core.enterScope(func_node);
    m_func->declareFuncParams(func_node);
    for (auto& p : *func_node.m_params) {
        if (!p || !p->is<Parameter>()) {
            continue;
        }
        auto& pd = static_cast<Parameter&>(*p);
        if (pd.m_value) {
            m_core.analyzeNode(pd.m_value);
        }
    }
    m_func->validateFuncDefaults(func_node);
    m_core.exitScope();
}
void DeclAnalyzer::validateThreadAttrs(const FuncDecl& func_node) {
    m_func->validateThreadAttrs(func_node);
}
void DeclAnalyzer::declareFuncParams(FuncDecl& func_node) {
    m_func->declareFuncParams(func_node);
}
void DeclAnalyzer::analyzeLambdaCaptures(FuncDecl& func_node) {
    m_func->analyzeLambdaCaptures(func_node);
}
void DeclAnalyzer::analyzeDestructure(DestructureDecl& node) {
    m_destructure->analyzeDestructure(node);
}

} // namespace trust
