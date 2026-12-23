#include "optimize/analysis/usage.hpp"

#include "ast/ast_nodes.hpp"
#include "ast/ident_name.hpp"
#include "ast/owned_walk.hpp"
#include "ast/token_base.hpp"
#include "ir/hir_module.hpp"

#include <cstddef>
#include <optional>
#include <unordered_set>
#include <vector>

namespace trust::optimize {

namespace {

/// Непозиционная ссылка на объявление: точка использования (для диагностики) + объявление.
struct UseRef {
    const AstNodeBase* at = nullptr;
    const AstNodeBase* decl = nullptr;
};

} // namespace

std::unordered_set<const AstNodeBase*> collectUsage(const HirModule& hir, FunctionBinding& binding) {
    std::unordered_set<const AstNodeBase*> referencedDecls;
    std::vector<const IdentName*> idents;
    std::unordered_set<const IdentName*> calleeIdents;
    std::vector<UseRef> indirectUses;
    /// Один узел вызова может принадлежать нескольким слотам (`...` повторяет узел): сайт — это
    /// узел-вхождение, записывается ОДИН раз (иначе `addSiteUnit` нарушит контракт «ровно одна запись»).
    std::unordered_set<const CallExpr*> recordedSites;

    auto visit = [&](const AstNodeBase& node) {
        const ParserToken::Kind kind = node.kind();
        if (kind == ParserToken::Kind::Ident) {
            idents.push_back(node.as<IdentName>());
            return;
        }
        // Захват лямбды: Capture с resolvedDecl — ссылка на внешнее объявление (не параметр
        // собственной функции, не аргумент вызова).
        if (node.is<Capture>()) {
            if (const AstNodeBase* decl = node.as<Capture>()->resolvedDecl) {
                indirectUses.push_back(UseRef{&node, decl});
            }
            return;
        }
        // `@[matcher("fn")@]`: предикат вызывается из СГЕНЕРИРОВАННОГО кода без приведений,
        // поэтому его сайты вызова не наблюдаемы.
        if (kind == ParserToken::Kind::MatchingStmt) {
            if (const AstNodeBase* matcher = node.as<MatchStmt>()->m_matcherDecl) {
                indirectUses.push_back(UseRef{&node, matcher});
            }
            return;
        }
        if (kind != ParserToken::Kind::CallExpr) {
            return;
        }
        const auto& call = static_cast<const CallExpr&>(node);
        if (!call.m_callee || call.m_callee->kind() != ParserToken::Kind::Ident) {
            return;
        }
        const IdentName* callee = call.m_callee->as<IdentName>();
        calleeIdents.insert(callee);
        const std::optional<std::size_t> target = binding.groupIndexOf(callee->resolvedDecl);
        if (!target.has_value()) {
            return;
        }
        // Факты использования собираются для ВСЕХ привязок: допуск — решение `eligibility`, а не
        // условие сбора факта (зона не читает состояние другой зоны).
        if (recordedSites.insert(&call).second) {
            binding.at(*target).m_usage.sites.push_back(&call);
        }
    };

    walkOwnedRoots(hir.nodes(), visit);

    // Идентификаторы-значения: наблюдение параметра (Parameter) и escape функции (адрес/косвенный).
    for (const IdentName* ident : idents) {
        const AstNodeBase* decl = ident->resolvedDecl;
        if (decl == nullptr) {
            continue;
        }
        referencedDecls.insert(decl);
        if (calleeIdents.count(ident) != 0) {
            continue; // вызов — не использование как значение
        }
        if (const std::optional<std::size_t> target = binding.groupIndexOf(decl)) {
            UsageFacts& facts = binding.at(*target).m_usage;
            if (facts.firstValueUse == nullptr) {
                facts.firstValueUse = ident;
            }
        }
    }
    // Непозиционные ссылки (захват лямбды, matcher): сайты вызова из них не наблюдаемы.
    for (const UseRef& use : indirectUses) {
        referencedDecls.insert(use.decl);
        if (const std::optional<std::size_t> target = binding.groupIndexOf(use.decl)) {
            UsageFacts& facts = binding.at(*target).m_usage;
            if (facts.firstValueUse == nullptr) {
                facts.firstValueUse = use.at;
            }
        }
    }
    // Непрозрачность тела (`bodyHasCppEmbed`) — чистый предикат узла, вычисляется в точке
    // политики (`admitUsage`); хранимого факта нет ([antipatterns.forbidden]: без eager-derived-materialization).
    return referencedDecls;
}

} // namespace trust::optimize
