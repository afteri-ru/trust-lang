#include "symbols/table/scope_stack.hpp"

#include <algorithm>
#include <utility>

namespace trust {

const Symbol* Scope::lookup(const StorageKey& key) const {
    auto it = symbols.find(key);
    return it == symbols.end() ? nullptr : &it->second;
}

ScopeStack::ScopeStack() {
    Scope global;
    global.kind = ScopeKind::Global;
    m_allScopes.push_back(std::move(global));
    m_activePath.push_back(0);
}

void ScopeStack::push(const AstNodeBase* creator, ScopeKind kind) {
    Scope scope;
    scope.kind = kind;
    scope.creator = creator;
    scope.parent = m_activePath.back();
    m_allScopes.push_back(std::move(scope));
    m_activePath.push_back(m_allScopes.size() - 1);
}

std::vector<std::size_t> ScopeStack::pathTo(std::size_t nodeIndex) const {
    std::vector<std::size_t> path;
    std::size_t cur = nodeIndex;
    while (cur != Scope::kNoParent) {
        path.push_back(cur);
        if (cur == 0) {
            break;
        }
        cur = node(cur).parent;
    }
    std::reverse(path.begin(), path.end());
    return path;
}

std::optional<std::size_t> ScopeStack::enclosingScopeOf(const AstNodeBase* decl) const {
    if (decl == nullptr) {
        return std::nullopt;
    }
    for (std::size_t i = 1; i < m_allScopes.size(); ++i) {
        const Scope& scope = m_allScopes[i];
        if (scope.creator == decl) {
            return scope.parent == Scope::kNoParent ? std::size_t{0} : scope.parent;
        }
    }
    for (std::size_t i = 0; i < m_allScopes.size(); ++i) {
        const Scope& scope = m_allScopes[i];
        for (const auto& entry : scope.symbols) {
            if (entry.second.decl == decl) {
                return i;
            }
        }
    }
    return std::nullopt;
}

ScopeStack::LookupCursor::LookupCursor(LookupCursor&& other) noexcept
: owner(other.owner)
, saved(std::move(other.saved)) {
    other.owner = nullptr;
}

ScopeStack::LookupCursor& ScopeStack::LookupCursor::operator=(LookupCursor&& other) noexcept {
    if (this != &other) {
        if (owner != nullptr) {
            owner->m_lookupOverride = std::move(saved);
        }
        owner = other.owner;
        saved = std::move(other.saved);
        other.owner = nullptr;
    }
    return *this;
}

ScopeStack::LookupCursor::~LookupCursor() {
    if (owner != nullptr) {
        owner->m_lookupOverride = std::move(saved);
    }
}

ScopeStack::LookupCursor ScopeStack::lookupInScope(std::size_t nodeIndex) const {
    LookupCursor cursor;
    cursor.owner = this;
    cursor.saved = m_lookupOverride;
    m_lookupOverride = pathTo(nodeIndex);
    return cursor;
}

void ScopeStack::pop() {
    if (m_activePath.size() > 1) {
        node(m_activePath.back()).closed = true;
        m_activePath.pop_back();
    }
}

} // namespace trust
