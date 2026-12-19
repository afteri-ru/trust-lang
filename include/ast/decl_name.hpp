#pragma once

// Единый аксессор имени объявления: имя trust-сущности, эмитируемое в C++ как идентификатор.
// TypeDecl — Binary-обёртка (`Name ::= ...`): trust-имя лежит в m_left, а не в тексте узла.

#include "ast/nodes/decl_nodes.hpp"
#include "ast/nodes/expr_nodes.hpp"
#include "ast/token_base.hpp"

#include <string_view>

namespace trust {

/// Узлы-объявления, чьё trust-имя может эмитироваться в C++ как идентификатор.
[[nodiscard]] inline bool isDeclarationNodeKind(ParserToken::Kind kind) noexcept {
    return kind == ParserToken::Kind::TypeDecl || kind == ParserToken::Kind::VarDecl || kind == ParserToken::Kind::FuncDecl ||
           kind == ParserToken::Kind::ClassDecl || kind == ParserToken::Kind::StructDecl || kind == ParserToken::Kind::EnumDecl ||
           kind == ParserToken::Kind::DestructureDecl || kind == ParserToken::Kind::ScopeBlock;
}

/// Объявленное имя узла-объявления (пустое — имя не объявляется узлом).
[[nodiscard]] inline std::string_view declaredNameOf(const AstNodeBase& node) noexcept {
    if (node.kind() == ParserToken::Kind::TypeDecl) {
        const auto* binary = node.as<Binary>();
        const AstNodeBase* left = binary != nullptr ? binary->m_left.get() : nullptr;
        const HasText* text = left != nullptr ? left->as_text() : nullptr;
        return text != nullptr ? text->text() : std::string_view();
    }
    const HasText* text = node.as_text();
    return text != nullptr ? text->text() : std::string_view();
}

} // namespace trust
