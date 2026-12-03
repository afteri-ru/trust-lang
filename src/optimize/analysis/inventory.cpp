#include "optimize/analysis/inventory.hpp"

#include "ast/ast_nodes.hpp"
#include "ast/owned_walk.hpp"
#include "ast/value_slots.hpp"
#include "ast/value_state.hpp"

namespace trust::optimize {

TypeId argumentTypeAt(const CallExpr& call, std::size_t position) {
    const AstNodeBase* arg = ast::argumentValueAt(call, position);
    if (arg == nullptr) {
        return INVALID_TYPE_ID;
    }
    return ast::materializedValueType(*arg).getTypeId();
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