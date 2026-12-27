#pragma once
// Shared helpers used by several Term->AST conversion TUs.

#include "ast/ast_nodes.hpp"
#include "ast/term_to_ast.hpp"
#include "ast/token.hpp"

#include <vector>

namespace trust {

namespace detail {

/// Переносит атрибуты `@[...@]` терма в узел (единая точка для всех конвертеров).
void convertAttrsToNode(const TermPtr& term, AstNodePtr& node, ConvertServices& ctx);

/// Есть ли у терма конвертируемые дети (TRUST_* пропускаются).
bool hasConvertibleChildren(const TermPtr& term);

/// Типовые параметры объявления (`term->m_template`) → AST-биндеры (`TemplateParam` с границей).
/// ЕДИНЫЙ разбор для функций (`:=`) и generic-лямбд: `<T>`/`<T:Bound>`/пак.
std::vector<AstNodePtr> convertTemplateBinders(const TermPtr& term, ConvertServices& ctx);

} // namespace detail

void appendDictElementsFromArgs(ConvertServices& ctx, const TermPtr& term, DictLiteralNode& node);
bool argIsTypeForm(const TermPtr& argTerm);
bool isAllTupleTypeArgs(const TermPtr& term);
AstNodePtr buildStringFormatCall(ParserToken::Kind litKind, const TermPtr& term, ConvertServices& ctx);

} // namespace trust
