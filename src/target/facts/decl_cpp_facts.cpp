#include "target/decl_cpp_facts.hpp"

#include <utility>

namespace trust {

void DeclCppFacts::setCppName(DeclId id, std::string cppName) {
    m_byDecl[id].cppName = std::move(cppName);
}

std::string_view DeclCppFacts::cppNameOf(DeclId id) const noexcept {
    auto it = m_byDecl.find(id);
    return it == m_byDecl.end() ? std::string_view{} : std::string_view{it->second.cppName};
}

void DeclCppFacts::setCppAliasName(DeclId id, std::string cppAlias) {
    m_byDecl[id].cppAlias = std::move(cppAlias);
}

std::string_view DeclCppFacts::cppAliasNameOf(DeclId id) const noexcept {
    auto it = m_byDecl.find(id);
    return it == m_byDecl.end() ? std::string_view{} : std::string_view{it->second.cppAlias};
}

} // namespace trust
