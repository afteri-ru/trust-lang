#include "semantic/core/chained_comparison.hpp"

#include "ast/binary_op.hpp"
#include "ast/ident_name.hpp"
#include "ast/ast_nodes.hpp"
#include "ast/token.hpp"
#include "ast/token_type.hpp"
#include "session/context.hpp"

#include <cstddef>
#include <iterator>
#include <memory>
#include <string>
#include <vector>

namespace trust {

namespace {

// Арифметические сравнения, участвующие в цепочке. Точное сравнение `===`/`!==`, проверки
// членов/интерфейса (`~`/`~~`/`<~`/`<~~`) и каст (`~>`/`~>?`) в цепочку не входят.
bool isChainOp(BinaryOp op) noexcept {
    return op == BinaryOp::Lt || op == BinaryOp::Gt || op == BinaryOp::Le || op == BinaryOp::Ge || op == BinaryOp::Eq || op == BinaryOp::Ne;
}

bool chainRoot(const AstNodePtr& node) {
    if (!node || node->kind() != ParserToken::Kind::CompareOp) {
        return false;
    }
    const auto& binary = static_cast<const Binary&>(*node);
    if (!isChainOp(binary.m_op) || !binary.m_left || binary.m_left->kind() != ParserToken::Kind::CompareOp) {
        return false;
    }
    return isChainOp(static_cast<const Binary&>(*binary.m_left).m_op);
}

void rewriteExprTree(AstNodePtr& node, std::vector<AstNodePtr>& hoisted, ChainComparisonContext& ctx);

/// Разворачивает левую ассоциативную цепочку `((a op1 b) op2 c) ...` в (операнды, операторы).
void flattenChain(AstNodePtr& node, std::vector<AstNodePtr>& operands, std::vector<BinaryOp>& ops) {
    auto& binary = static_cast<Binary&>(*node);
    AstNodePtr left = std::move(binary.m_left);
    if (left && left->kind() == ParserToken::Kind::CompareOp && isChainOp(static_cast<const Binary&>(*left).m_op)) {
        flattenChain(left, operands, ops);
    } else {
        operands.push_back(std::move(left));
    }
    ops.push_back(binary.m_op);
    operands.push_back(std::move(binary.m_right));
}

AstNodePtr makeCompare(BinaryOp op, AstNodePtr left, AstNodePtr right) {
    auto cmp = std::make_shared<Binary>(ParserToken::Kind::CompareOp, std::move(left), std::move(right));
    cmp->m_op = op;
    return cmp;
}

AstNodePtr makeLogicalAnd(AstNodePtr left, AstNodePtr right) {
    auto node = std::make_shared<Binary>(ParserToken::Kind::LogicalOp, std::move(left), std::move(right));
    node->m_op = BinaryOp::LogicalAnd;
    return node;
}

void rewriteChain(AstNodePtr& node, std::vector<AstNodePtr>& hoisted, ChainComparisonContext& ctx) {
    std::vector<AstNodePtr> operands;
    std::vector<BinaryOp> ops;
    flattenChain(node, operands, ops);
    // Вложенные цепочки внутри операндов (напр. средний операнд сам — цепочка).
    for (auto& operand : operands) {
        rewriteExprTree(operand, hoisted, ctx);
    }

    AstNodePtr result;
    AstNodePtr previous = std::move(operands.front());
    for (std::size_t i = 0; i < ops.size(); ++i) {
        AstNodePtr right;
        AstNodePtr nextPrevious;
        if (i + 1 == ops.size()) {
            right = std::move(operands[i + 1]);
        } else {
            const std::string temp = "trust_cmp_" + std::to_string(++ctx.counter);
            hoisted.push_back(std::make_shared<VarDecl>(temp, nullptr, std::move(operands[i + 1])));
            right = std::make_shared<IdentName>(temp);
            nextPrevious = std::make_shared<IdentName>(temp);
        }
        AstNodePtr cmp = makeCompare(ops[i], std::move(previous), std::move(right));
        result = result ? makeLogicalAnd(std::move(result), std::move(cmp)) : std::move(cmp);
        previous = std::move(nextPrevious);
    }
    node = std::move(result);
}

void rewriteExprTree(AstNodePtr& node, std::vector<AstNodePtr>& hoisted, ChainComparisonContext& ctx) {
    if (!node) {
        return;
    }
    if (chainRoot(node)) {
        rewriteChain(node, hoisted, ctx);
        return;
    }
    if (isScopeFormingKind(node->kind())) {
        return;
    }
    std::vector<AstNodePtr*> slots;
    node->collectChildren(slots);
    for (AstNodePtr* child : slots) {
        if (child && *child) {
            rewriteExprTree(*child, hoisted, ctx);
        }
    }
}

/// Условие цикла переоценивается на каждой итерации: поднять средний операнд до цикла значило бы
/// изменить семантику. Диагностируем и заменяем цепочку на ErrorExpr (fail-closed, без каскада).
void failChainsInLoopCondition(AstNodePtr& node, ChainComparisonContext& ctx) {
    if (!node) {
        return;
    }
    if (chainRoot(node)) {
        if (ctx.ctx) {
            ctx.ctx->diag().report(Severity::Error, node->range(),
                                   "chained comparison in a loop condition is not supported: the middle operand would be "
                                   "evaluated once instead of per iteration; store the comparison in a variable first");
        }
        node = std::make_shared<ErrorExpr>(std::move(node));
        return;
    }
    if (isScopeFormingKind(node->kind())) {
        return;
    }
    std::vector<AstNodePtr*> slots;
    node->collectChildren(slots);
    for (AstNodePtr* child : slots) {
        if (child && *child) {
            failChainsInLoopCondition(*child, ctx);
        }
    }
}

void rewriteStmtList(std::vector<AstNodePtr>& body, ChainComparisonContext& ctx);

void rewriteStmtNode(AstNodePtr& node, std::vector<AstNodePtr>& hoisted, ChainComparisonContext& ctx) {
    if (!node) {
        return;
    }
    if (is_block_kind(node->kind())) {
        rewriteStmtList(node->as_sequence()->m_body, ctx);
        return;
    }
    if (node->kind() == ParserToken::Kind::CatchBlock) {
        rewriteStmtList(node->as_sequence()->m_body, ctx);
        return;
    }
    TRUST_PARTIAL_ENUM_SWITCH_BEGIN
    switch (node->kind()) {
    case ParserToken::Kind::FuncDecl: {
        auto& func = static_cast<FuncDecl&>(*node);
        if (auto* funcBody = func.body()) {
            rewriteStmtList(*funcBody, ctx);
        }
        return;
    }
    case ParserToken::Kind::IfStmt: {
        auto& stmt = static_cast<IfStmt&>(*node);
        // Временные условия обязаны жить в скоупе init (видят init-объявления и предшествуют условию).
        std::vector<AstNodePtr> initTemps;
        for (auto& init : stmt.m_init) {
            rewriteExprTree(init, initTemps, ctx);
        }
        rewriteExprTree(stmt.m_cond, initTemps, ctx);
        for (auto& temp : initTemps) {
            stmt.m_init.push_back(std::move(temp));
        }
        std::vector<AstNodePtr> nested;
        rewriteStmtNode(stmt.m_body, nested, ctx);
        rewriteStmtNode(stmt.m_else, nested, ctx);
        return;
    }
    case ParserToken::Kind::WhileStmt: {
        auto& stmt = static_cast<WhileStmt&>(*node);
        std::vector<AstNodePtr> initTemps;
        for (auto& init : stmt.m_init) {
            rewriteExprTree(init, initTemps, ctx);
        }
        failChainsInLoopCondition(stmt.m_cond, ctx);
        for (auto& temp : initTemps) {
            stmt.m_init.push_back(std::move(temp));
        }
        std::vector<AstNodePtr> nested;
        rewriteStmtNode(stmt.m_body, nested, ctx);
        rewriteStmtNode(stmt.m_else, nested, ctx);
        return;
    }
    case ParserToken::Kind::DoWhileStmt: {
        auto& stmt = static_cast<DoWhileStmt&>(*node);
        failChainsInLoopCondition(stmt.m_cond, ctx);
        std::vector<AstNodePtr> nested;
        rewriteStmtNode(stmt.m_body, nested, ctx);
        rewriteStmtNode(stmt.m_else, nested, ctx);
        return;
    }
    case ParserToken::Kind::MatchingStmt: {
        auto& stmt = static_cast<MatchStmt&>(*node);
        std::vector<AstNodePtr> initTemps;
        for (auto& init : stmt.m_init) {
            rewriteExprTree(init, initTemps, ctx);
        }
        rewriteExprTree(stmt.m_value, initTemps, ctx);
        for (auto& temp : initTemps) {
            stmt.m_init.push_back(std::move(temp));
        }
        std::vector<AstNodePtr> nested;
        for (auto& matchCase : stmt.m_cases) {
            rewriteStmtNode(matchCase.body, nested, ctx);
        }
        rewriteStmtNode(stmt.m_default, nested, ctx);
        return;
    }
    case ParserToken::Kind::WithStmt: {
        auto& stmt = static_cast<WithStmt&>(*node);
        // Временные биндингов вставляются в m_locks (свой скоуп `with`), а не во внешний список:
        // они видят ранее захваченные биндинги и предшествуют биндингу, который их использует.
        std::vector<std::pair<AstNodePtr, AstNodePtr>> locks;
        locks.reserve(stmt.m_locks.size());
        for (auto& [lock, binding] : stmt.m_locks) {
            std::vector<AstNodePtr> bindingTemps;
            rewriteExprTree(lock, bindingTemps, ctx);
            rewriteExprTree(binding, bindingTemps, ctx);
            for (auto& temp : bindingTemps) {
                locks.emplace_back(nullptr, std::move(temp));
            }
            locks.emplace_back(std::move(lock), std::move(binding));
        }
        stmt.m_locks = std::move(locks);
        std::vector<AstNodePtr> nested;
        rewriteStmtNode(stmt.m_body, nested, ctx);
        rewriteStmtNode(stmt.m_else, nested, ctx);
        rewriteStmtNode(stmt.m_finally, nested, ctx);
        return;
    }
    case ParserToken::Kind::TryCatchStmt: {
        auto& stmt = static_cast<TryCatchStmt&>(*node);
        rewriteStmtList(stmt.m_body, ctx);
        std::vector<AstNodePtr> nested;
        for (auto& catchBlock : stmt.m_catches) {
            rewriteStmtNode(catchBlock, nested, ctx);
        }
        rewriteStmtNode(stmt.m_else, nested, ctx);
        rewriteStmtNode(stmt.m_finally, nested, ctx);
        return;
    }
    default: {
        rewriteExprTree(node, hoisted, ctx);
        return;
    }
    }
    TRUST_PARTIAL_ENUM_SWITCH_END
}

void rewriteStmtList(std::vector<AstNodePtr>& body, ChainComparisonContext& ctx) {
    for (std::size_t i = 0; i < body.size(); ++i) {
        std::vector<AstNodePtr> hoisted;
        rewriteStmtNode(body[i], hoisted, ctx);
        if (!hoisted.empty()) {
            const std::size_t count = hoisted.size();
            body.insert(body.begin() + static_cast<std::ptrdiff_t>(i), std::make_move_iterator(hoisted.begin()),
                        std::make_move_iterator(hoisted.end()));
            i += count; // временные уже переписаны в rewriteChain; повторно не обходим
        }
    }
}

} // namespace

void rewriteChainedComparison(std::vector<AstNodePtr>& body, ChainComparisonContext& ctx) {
    rewriteStmtList(body, ctx);
}

} // namespace trust