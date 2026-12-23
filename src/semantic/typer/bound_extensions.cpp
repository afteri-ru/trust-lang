#include "semantic/typer/bound_extensions.hpp"

#include "ast/ast_nodes.hpp"
#include "location/decl_node_index.hpp"
#include "semantic/typer/extension_lookup.hpp"
#include "symbols/table/symbol.hpp"
#include "types/call.hpp"
#include "utils/strings.hpp"

#include <algorithm>
#include <string>
#include <vector>

namespace trust {

namespace {

struct DeclarationLookup {
    const SymbolTable* symbols = nullptr;
    const AstNodeBase* decl = nullptr;

    const Symbol* operator()(const AstNodeBase* ownerDecl, std::string_view typeScopeNamespace, std::string_view name) const {
        (void)ownerDecl; // область — объявление ограниченной сущности ([call.scope-aware-bounds]), не владельца типа
        return symbols->resolveTypeScopeMember(decl, typeScopeNamespace, name);
    }
};

const Symbol* resolveInDeclarationScope(void* ctx, const AstNodeBase* ownerDecl, std::string_view typeScopeNamespace, std::string_view name) {
    return (*static_cast<DeclarationLookup*>(ctx))(ownerDecl, typeScopeNamespace, name);
}

std::vector<BoundFreeExtension> boundFreeExtensionCandidates(void* ctx, TypeId candidate, std::string_view memberName) {
    return static_cast<BoundExtensionScope*>(ctx)->candidates(candidate, memberName);
}

/// Дополняет список объявлений-владельцев type-scope расширений (единый сборщик для фабрик).
void appendExtensionDeclarations(const ExtensionCandidateSet& set, std::vector<const AstNodeBase*>& out) {
    out.reserve(out.size() + set.entries.size());
    for (const ExtensionCandidate& candidate : set.entries) {
        out.push_back(candidate.declarationScope);
    }
}

} // namespace

void appendBoundDeclarations(AnalysisContext& actx, const Symbol& symbol, std::vector<const AstNodeBase*>& out) {
    const std::size_t before = out.size();
    const CallableRegistry& callables = actx.ctx().readTypes().callables();
    for (const CallableId id : symbol.overloads) {
        const DeclId declId = callables.get(id).decl;
        if (!declId.isValid()) {
            continue;
        }
        if (const AstNodeBase* node = actx.ctx().declNodes().find(declId)) {
            out.push_back(node);
        }
    }
    if (out.size() == before && symbol.decl != nullptr) {
        out.push_back(symbol.decl);
    }
}

void appendBoundDeclarations(AnalysisContext& actx, const MethodRef& method, std::vector<const AstNodeBase*>& out) {
    for (const CallableOverload& entry : method.entries) {
        if (!entry.decl.isValid()) {
            continue;
        }
        if (const AstNodeBase* node = actx.ctx().declNodes().find(entry.decl)) {
            out.push_back(node);
        }
    }
}

BoundExtensionScope::BoundExtensionScope(AnalysisContext& actx, std::vector<const AstNodeBase*> declarations)
: m_reg(actx.registry().read())
, m_symbols(&actx.symbols())
, m_declNodes(&actx.ctx().declNodes())
, m_declarations(std::move(declarations)) {
}

BoundExtensionScope::BoundExtensionScope(const TypeReadModel& reg, const SymbolTable& symbols, const AstNodeBase* declaration)
: m_reg(reg)
, m_symbols(&symbols)
, m_declNodes(symbols.declNodes())
, m_declarations(declaration != nullptr ? std::vector<const AstNodeBase*>{declaration} : std::vector<const AstNodeBase*>{}) {
}

BoundExtensionScope BoundExtensionScope::forSymbol(AnalysisContext& actx, const Symbol& symbol) {
    std::vector<const AstNodeBase*> decls;
    appendBoundDeclarations(actx, symbol, decls);
    return BoundExtensionScope(actx, std::move(decls));
}

BoundExtensionScope BoundExtensionScope::forMethod(AnalysisContext& actx, const MethodRef& method) {
    std::vector<const AstNodeBase*> decls;
    appendBoundDeclarations(actx, method, decls);
    return BoundExtensionScope(actx, std::move(decls));
}

BoundExtensionScope BoundExtensionScope::forCandidates(AnalysisContext& actx, const ExtensionCandidateSet& set) {
    std::vector<const AstNodeBase*> decls;
    appendExtensionDeclarations(set, decls);
    return BoundExtensionScope(actx, std::move(decls));
}

BoundExtensionScope BoundExtensionScope::forMemberAndExtensions(AnalysisContext& actx, const MethodRef* method, const ExtensionCandidateSet& set) {
    std::vector<const AstNodeBase*> decls;
    if (method != nullptr) {
        appendBoundDeclarations(actx, *method, decls);
    }
    appendExtensionDeclarations(set, decls);
    return BoundExtensionScope(actx, std::move(decls));
}

BoundExtensionScope BoundExtensionScope::none(AnalysisContext& actx) {
    return BoundExtensionScope(actx, {});
}

BoundFreeExtensionProvider BoundExtensionScope::provider() noexcept {
    return BoundFreeExtensionProvider{this, &boundFreeExtensionCandidates};
}

std::vector<BoundFreeExtension> BoundExtensionScope::candidates(TypeId candidate, std::string_view memberName) {
    std::vector<BoundFreeExtension> out;
    if (candidate == INVALID_TYPE_ID || memberName.empty()) {
        return out;
    }
    const TypeReadModel& reg = m_reg;
    for (const AstNodeBase* decl : m_declarations) {
        if (decl == nullptr) {
            continue;
        }
        DeclarationLookup lookup{m_symbols, decl};
        ExtensionCandidateSet set{};
        if (!collectExtensionCandidates(reg, memberName, candidate, &resolveInDeclarationScope, &lookup, m_declNodes, set)) {
            continue;
        }
        for (const ExtensionCandidate& candidate : set.entries) {
            const TypeId sig = reg.store().desugaredTypeId(candidate.signature);
            if (sig == INVALID_TYPE_ID) {
                continue;
            }
            const bool duplicate = std::any_of(out.begin(), out.end(),
                                               [&](const BoundFreeExtension& existing) { return reg.identity().sameSemanticType(existing.signature, sig); });
            if (duplicate) {
                continue;
            }
            BoundFreeExtension entry;
            entry.signature = sig;
            entry.qualifiedName = candidate.qualifiedName;
            out.push_back(std::move(entry));
        }
    }
    return out;
}

} // namespace trust
