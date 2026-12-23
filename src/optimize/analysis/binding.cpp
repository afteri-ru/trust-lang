#include "optimize/analysis/binding.hpp"

#include "ast/ast_nodes.hpp"
#include "ast/token_base.hpp"
#include "ir/hir_module.hpp"
#include "location/decl_id.hpp"
#include "semantic/semantic_model.hpp"
#include "utils/error.hpp"

#include <cstddef>
#include <map>
#include <optional>
#include <utility>
#include <vector>

namespace trust::optimize {

namespace {

/// Тип-тело record/native-класс: вложенные туда FuncDecl — МЕТОДЫ, не свободные функции.
/// (`EnumDecl` — `Sequence` с `EnumMember`; `FuncDecl` в ней не встречается.)
bool isTypeBodyKind(ParserToken::Kind kind) noexcept {
    return kind == ParserToken::Kind::ClassDecl || kind == ParserToken::Kind::StructDecl;
}

/// Обход HIR с контекстом вложенности (детерминированный порядок — [determinism.reproducibility]).
/// `insideFunction`: объявление внутри тела функции — локальная сущность, а не свободная функция
/// (её C++-определение не эмитится как top-level, поэтому представление к ней не применяется).
template <typename Fn>
void visitNode(const AstNodeBase& node, bool insideType, bool insideFunction, Fn& fn) {
    fn(node, insideType, insideFunction);
    const bool childInsideType = insideType || isTypeBodyKind(node.kind());
    const bool childInsideFunction = insideFunction || node.kind() == ParserToken::Kind::FuncDecl;
    for (const AstNodePtr& child : node.children()) {
        if (child != nullptr) {
            visitNode(*child, childInsideType, childInsideFunction, fn);
        }
    }
}

} // namespace

std::optional<std::size_t> FunctionBinding::groupIndexOf(const AstNodeBase* node) const noexcept {
    if (node == nullptr) {
        return std::nullopt;
    }
    const auto it = m_groupOfNode.find(node);
    if (it == m_groupOfNode.end()) {
        return std::nullopt;
    }
    return it->second;
}

FunctionBinding collectBinding(const HirModule& hir, const SemanticModel& semantics) {
    FunctionBinding binding;
    std::map<DeclId, std::size_t> groupOfCanonical;
    auto collect = [&](const AstNodeBase& node, bool insideType, bool insideFunction) {
        if (insideType || insideFunction || node.kind() != ParserToken::Kind::FuncDecl) {
            return;
        }
        const auto& fn = static_cast<const FuncDecl&>(node);
        // Лямбда, алиас имени (`f :- g;`) и делегат (`f := g;`) НЕ эмитят собственную C++-функцию:
        // вызовы нормализуются на цель, поэтому своего представления у них нет.
        if (fn.isLambda() || fn.aliasKind() != AliasKind::None || fn.isDelegate()) {
            return;
        }
        const FunctionTypeData* signature = declaredSignatureOf(semantics, fn);
        // Валидный прогон обязан разрешить сигнатуру каждой свободной функции: иначе это нарушение
        // контракта семантики ([write-point-check]), а не «нечего решать». Не тихий пропуск.
        EXPECT(signature != nullptr && "a valid semantic run must resolve every free function signature");

        // Привязка = КАНОНИЧЕСКОЕ объявление (владелец факта — таблица символов): forward и
        // определение одной функции имеют один `DeclId`, разные перегрузки/области — разные.
        // Строковая идентичность (module/имя/namespace-путь) не строится ([fact.owner]/[identity.two-domains]).
        const DeclId canonical = semantics.canonicalDeclOf(fn);
        EXPECT(canonical.isValid() && "a valid semantic run registers every free function in the symbol table");
        const auto found = groupOfCanonical.find(canonical);
        std::size_t index = binding.size();
        if (found != groupOfCanonical.end()) {
            index = found->second;
        } else {
            FunctionGroup group;
            group.m_decl.signature = signature;
            binding.m_groups.push_back(std::move(group));
            groupOfCanonical.emplace(canonical, index);
        }
        FunctionGroup& group = binding.at(index);
        group.m_decl.nodes.push_back(&fn);
        if (fn.hasBody()) {
            EXPECT(group.m_decl.body == nullptr && "one function has at most one body (forward + definition)");
            group.m_decl.body = &fn;
        }
        const bool inserted = binding.m_groupOfNode.emplace(&fn, index).second;
        EXPECT(inserted && "a FuncDecl node belongs to exactly one function group");
    };
    for (const AstNodePtr& root : hir.nodes()) {
        if (root != nullptr) {
            visitNode(*root, false, false, collect);
        }
    }
    return binding;
}

const FuncDecl& FunctionGroup::representativeOf() const {
    EXPECT(!m_decl.nodes.empty() && "a function group always has at least one declaration node");
    if (m_decl.body != nullptr) {
        return *m_decl.body;
    }
    return *m_decl.nodes.front();
}

} // namespace trust::optimize