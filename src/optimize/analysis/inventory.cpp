#include "optimize/analysis/inventory.hpp"

#include "ast/ast_nodes.hpp"
#include "ast/owned_walk.hpp"
#include "ast/value_state.hpp"

namespace trust::optimize {

const AstNodeBase* argumentValueAt(const CallExpr& call, std::size_t position) {
    if (call.boundArgs.has_value()) {
        // Канонический список владельца: значения уже в ПОРЯДКЕ ПАРАМЕТРОВ (именованные/
        // default-аргументы разложены семантикой). Индекс позиции = индекс параметра.
        if (position >= call.boundArgs->size()) {
            return nullptr;
        }
        return (*call.boundArgs)[position];
    }
    if (!call.m_args || position >= call.m_args->size()) {
        return nullptr;
    }
    const AstNodePtr& node = (*call.m_args)[position];
    if (node == nullptr) {
        return nullptr;
    }
    if (node->kind() == ParserToken::Kind::ArgNode) {
        return static_cast<const ArgNode&>(*node).m_value.get();
    }
    return node.get();
}

TypeId argumentTypeAt(const CallExpr& call, std::size_t position) {
    const AstNodeBase* arg = argumentValueAt(call, position);
    if (arg == nullptr) {
        return INVALID_TYPE_ID;
    }
    return ast::materializedValueType(*arg).getTypeId();
}

const ArgNode* parameterAt(const FuncDecl& fn, std::size_t index) noexcept {
    if (!fn.m_params || index >= fn.m_params->size()) {
        return nullptr;
    }
    const AstNodePtr& param = (*fn.m_params)[index];
    if (param == nullptr || !param->is<ArgNode>()) {
        return nullptr;
    }
    return param->as<ArgNode>();
}

bool bodyHasCppEmbed(const FuncDecl& body) {
    bool found = false;
    walkOwnedNodes(body, [&](const AstNodeBase& node) {
        if (node.kind() == ParserToken::Kind::EmbedExpr) {
            found = true;
        }
    });
    return found;
}

} // namespace trust::optimize