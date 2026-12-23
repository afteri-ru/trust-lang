#include "semantic/ref/stack_check_infer.hpp"

#include "attrs/attr_builtin.hpp"
#include "attrs/attr_pool.hpp"
#include "location/decl_id.hpp"
#include "semantic/core/pass.hpp"
#include "semantic/diag.hpp"
#include "semantic/ref/stack_check.hpp"
#include "session/context.hpp"
#include "utils/strings.hpp"

#include <algorithm>
#include <string>
#include <tuple>
#include <vector>

namespace trust {

void inferStackCheck(AnalysisContext& actx, const AstCallGraph& graph) {
    const auto mode = semantic::stackCheckModeFromOptions(actx.ctx().opts());
    if (mode != analysis::StackCheckMode::kRecursion && mode != analysis::StackCheckMode::kAuto) {
        return;
    }
    const AttrPool& attrs = actx.ctx().attrs();
    const auto stackCheckId = attrs.lookup(attr::StackCheck);
    const std::vector<bool> recursive = graph.recursiveFlags();

    // Порядок диагностик — по диапазону объявления (begin, затем end), tie-break — DeclId/имя ([determinism.reproducibility]),
    // а не порядок узлов графа.
    std::vector<const FuncDecl*> candidates;
    candidates.reserve(graph.nodes.size());
    for (std::size_t i = 0; i < recursive.size() && i < graph.nodes.size(); ++i) {
        if (recursive[i] && graph.nodes[i] != nullptr) {
            candidates.push_back(graph.nodes[i]);
        }
    }
    std::stable_sort(candidates.begin(), candidates.end(), [](const FuncDecl* a, const FuncDecl* b) {
        if (const auto cmp = a->range() <=> b->range(); cmp != 0) {
            return cmp < 0;
        }
        const DeclId da = a->declId();
        const DeclId db = b->declId();
        if (da.isValid() && db.isValid() && (da.ownerHash() != db.ownerHash() || da.ordinal() != db.ordinal())) {
            return std::tuple{da.ownerHash(), da.ordinal()} < std::tuple{db.ownerHash(), db.ordinal()};
        }
        return requiredText(*a) < requiredText(*b);
    });

    for (const FuncDecl* f : candidates) {
        const bool guarded = stackCheckId.has_value() && f->has_attr(*stackCheckId);
        if (mode == analysis::StackCheckMode::kAuto && stackCheckId.has_value() && !guarded) {
            // Авто-маркировка рекурсивной функции: транспилятор увидит атрибут при резолве callee
            // и вставит check_stack_limit() перед каждым вызовом.
            const_cast<FuncDecl*>(f)->addAttr(*stackCheckId, /*manual=*/false);
            continue;
        }
        if (mode == analysis::StackCheckMode::kRecursion && !guarded) {
            actx.ctx().report(f->range(), semantic::DiagId::StackCheckInfer,
                              "recursive function '{}' is not protected against stack overflow; add @[stack_check@] "
                              "or use --stack-check=auto",
                              std::string(requiredText(*f)));
        }
    }
}

} // namespace trust
