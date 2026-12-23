#include "target/decl_cpp_facts.hpp"

#include "utils/error.hpp"

#include <utility>

namespace trust {

void DeclCppFacts::setCppName(DeclId id, std::string cppName) {
    // [representation.operation-catalog]/D1: целевой C++-имя объявления неизменяемо после назначения (повтор — только тем же
    // значением); переприсваивание иного значения — ICE, а не тихая подмена символа.
    const auto it = m_byDecl.find(id);
    if (it != m_byDecl.end() && !it->second.cppName.empty()) {
        EXPECT((it->second.cppName == cppName) && "DeclCppFacts::setCppName must not overwrite an assigned C++ name");
        return;
    }
    m_byDecl[id].cppName = std::move(cppName);
}

std::string_view DeclCppFacts::cppNameOf(DeclId id) const noexcept {
    auto it = m_byDecl.find(id);
    return it == m_byDecl.end() ? std::string_view{} : std::string_view{it->second.cppName};
}

void DeclCppFacts::setCppAliasName(DeclId id, std::string cppAlias) {
    const auto it = m_byDecl.find(id);
    if (it != m_byDecl.end() && !it->second.cppAlias.empty()) {
        EXPECT((it->second.cppAlias == cppAlias) && "DeclCppFacts::setCppAliasName must not overwrite an assigned alias");
        return;
    }
    m_byDecl[id].cppAlias = std::move(cppAlias);
}

std::string_view DeclCppFacts::cppAliasNameOf(DeclId id) const noexcept {
    auto it = m_byDecl.find(id);
    return it == m_byDecl.end() ? std::string_view{} : std::string_view{it->second.cppAlias};
}

void DeclCppFacts::setRequiredIncludes(DeclId id, std::vector<std::string> includes) {
    m_byDecl[id].requiredIncludes = std::move(includes);
}

std::span<const std::string> DeclCppFacts::requiredIncludesOf(DeclId id) const noexcept {
    auto it = m_byDecl.find(id);
    return it == m_byDecl.end() ? std::span<const std::string>{} : std::span<const std::string>(it->second.requiredIncludes);
}

void DeclCppFacts::setBodyInHeader(DeclId id, bool value) {
    m_byDecl[id].bodyInHeader = value;
}

bool DeclCppFacts::bodyInHeaderOf(DeclId id) const noexcept {
    auto it = m_byDecl.find(id);
    return it != m_byDecl.end() && it->second.bodyInHeader;
}

} // namespace trust
