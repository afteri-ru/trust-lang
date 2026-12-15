// Реализация модели горячести (см. include/ir/hotness.hpp).
#include "ir/hotness.hpp"

#include "ast/ast_nodes.hpp"
#include "attrs/attr_builtin.hpp"
#include "utils/error.hpp"

#include <cstddef>
#include <functional>
#include <utility>
#include <vector>

namespace trust::flow {

namespace {

/// Обратные рёбра: ребро в блок, находящийся на стеке DFS, — обратное (цикл). Итеративный DFS.
void collectBackEdges(const ControlFlowGraph& cfg, std::vector<std::pair<std::size_t, std::size_t>>& out) {
    if (cfg.entry >= cfg.blocks.size()) {
        return;
    }
    struct Frame {
        std::size_t block = 0;
        std::size_t next = 0;
    };
    std::vector<unsigned char> color(cfg.blocks.size(), 0); // 0 — белый, 1 — серый, 2 — чёрный
    std::vector<Frame> stack;
    color[cfg.entry] = 1;
    stack.push_back({cfg.entry, 0});
    while (!stack.empty()) {
        Frame& frame = stack.back();
        const FlowBlock& block = cfg.blocks[frame.block];
        if (frame.next >= block.successors.size()) {
            color[frame.block] = 2;
            stack.pop_back();
            continue;
        }
        const std::size_t to = block.successors[frame.next++].target;
        if (to >= cfg.blocks.size()) {
            continue;
        }
        if (color[to] == 1) {
            out.emplace_back(frame.block, to);
        } else if (color[to] == 0) {
            color[to] = 1;
            stack.push_back({to, 0});
        }
    }
}

} // namespace

HotnessModel computeHotness(const MirModule& mir, const AttrPool& attrs, const std::vector<AstNodePtr>& hirRoots) {
    HotnessModel model;
    for (const MirFunction& function : mir.functions) {
        const FuncDecl* decl = function.func;
        if (decl == nullptr || function.cfg.blocks.empty()) {
            continue;
        }
        std::vector<std::pair<std::size_t, std::size_t>> backEdges;
        collectBackEdges(function.cfg, backEdges);
        if (!backEdges.empty()) {
            model.markHot(decl);
        }
    }
    // Подсказки — факт ОБЪЯВЛЕНИЯ, а не одного узла: `@[hot@]`/`@[cold@]` на forward-объявлении
    // действует так же, как на определении (группа Optimize собирает флаги со всех узлов).
    std::function<void(const AstNodeBase*)> applyHints = [&](const AstNodeBase* node) {
        if (node == nullptr) {
            return;
        }
        if (node->kind() == ParserToken::Kind::FuncDecl) {
            const FuncDecl& fn = static_cast<const FuncDecl&>(*node);
            if (const AstNodeAttr* declAttrs = fn.as_attr(); declAttrs != nullptr) {
                const bool hintHot = declAttrs->has_attr(attrs, attr::Hot);
                const bool hintCold = declAttrs->has_attr(attrs, attr::Cold);
                // Взаимоисключение на одном узле диагностирует семантика; здесь холод приоритетнее.
                if (hintCold) {
                    model.markCold(&fn);
                } else if (hintHot) {
                    model.markHot(&fn);
                }
            }
        }
        for (const AstNodePtr& child : node->children()) {
            applyHints(child.get());
        }
    };
    for (const AstNodePtr& root : hirRoots) {
        applyHints(root.get());
    }
    return model;
}

} // namespace trust::flow
