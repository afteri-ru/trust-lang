#ifndef FUNCTION_GROUP_TEST_ACCESS_HPP
#define FUNCTION_GROUP_TEST_ACCESS_HPP
// Единственный seam ручных фикстур `FunctionGroup`: производственный код пишет подзаписи только через
// зоны-владельцы ([fact.owner] критерий 2), а тесты собирают группу напрямую.
#include "optimize/analysis/binding.hpp"

#include <cstddef>
#include <utility>
#include <vector>

namespace trust::optimize {

struct FunctionGroupTestAccess {
    static void setNodes(FunctionGroup& group, std::vector<const FuncDecl*> nodes) { group.m_decl.nodes = std::move(nodes); }
    static void setBody(FunctionGroup& group, const FuncDecl* body) { group.m_decl.body = body; }
    static void setSignature(FunctionGroup& group, const FunctionTypeData* signature) { group.m_decl.signature = signature; }
    static void setPolicy(FunctionGroup& group, std::vector<std::size_t> positions, bool admitted) {
        group.m_policy.candidatePositions = std::move(positions);
        group.m_policy.admitted = admitted;
    }
    static UsageFacts& usage(FunctionGroup& group) { return group.m_usage; }
};

} // namespace trust::optimize
#endif // FUNCTION_GROUP_TEST_ACCESS_HPP
