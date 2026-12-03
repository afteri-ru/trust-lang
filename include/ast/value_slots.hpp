#pragma once

// ЕДИНАЯ проекция AST «значение аргумента вызова / параметр объявления по ПОЗИЦИИ». Потребители
// (стадия `optimize`, кодоген) не разворачивают `boundArgs`/`m_args`/`ArgNode::m_value` сами (R1/R12):
// канонический порядок и разворот обёртки `ArgNode` определены здесь один раз.
//
// ⚠ `CallExpr::boundArgs` — канонический аргумент в порядке ПАРАМЕТРОВ (материализует семантика);
// синтаксический `m_args` читается только при отсутствии binding — это проекция того же факта.

#include "ast/nodes/decl_nodes.hpp"
#include "ast/nodes/expr_nodes.hpp"

#include <cstddef>

namespace trust::ast {

/// Число аргументов вызова в каноническом порядке (binding либо синтаксис).
[[nodiscard]] inline std::size_t argumentCount(const CallExpr& call) noexcept {
    return call.boundArgs.has_value() ? call.boundArgs->size() : (call.m_args.has_value() ? call.m_args->size() : 0);
}

/// Значение аргумента в ПОЗИЦИИ параметра; nullptr — позиции нет либо значение не задано.
[[nodiscard]] inline const AstNodeBase* argumentValueAt(const CallExpr& call, std::size_t position) noexcept {
    if (call.boundArgs.has_value()) {
        return position < call.boundArgs->size() ? (*call.boundArgs)[position].value : nullptr;
    }
    if (!call.m_args.has_value() || position >= call.m_args->size()) {
        return nullptr;
    }
    const AstNodePtr& node = (*call.m_args)[position];
    if (node == nullptr) {
        return nullptr;
    }
    if (node->kind() == ParserToken::Kind::ArgNode) {
        return node->as<ArgNode>()->m_value.get();
    }
    return node.get();
}

/// Запись привязанного аргумента по позиции; nullptr — позиции нет (binding не применялся).
[[nodiscard]] inline const BoundArgument* boundArgumentAt(const CallExpr& call, std::size_t position) noexcept {
    if (!call.boundArgs.has_value() || position >= call.boundArgs->size()) {
        return nullptr;
    }
    return &(*call.boundArgs)[position];
}

/// Узел параметра объявления по позиции; nullptr — позиции нет либо это не `ArgNode`.
[[nodiscard]] inline const ArgNode* parameterAt(const FuncDecl& fn, std::size_t index) noexcept {
    if (!fn.m_params.has_value() || index >= fn.m_params->size()) {
        return nullptr;
    }
    const AstNodePtr& param = (*fn.m_params)[index];
    if (param == nullptr || !param->is<ArgNode>()) {
        return nullptr;
    }
    return param->as<ArgNode>();
}

} // namespace trust::ast