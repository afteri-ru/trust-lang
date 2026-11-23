#pragma once

// Граф вызовов уровня AST: узлы — функции/методы (по указателю канонического объявления), рёбра —
// вызовы. ЕДИНОЕ представление графа для сходимости эффектов (semantic/verify/function_attrs) и
// обнаружения рекурсии (semantic/ref/stack_check_infer). Компоненты сильной связности — общая
// утилита `utils/graph.hpp` (Tarjan), без собственных обходов.

#include "ast/ast_nodes.hpp"
#include "utils/graph.hpp"

#include <algorithm>
#include <cstddef>
#include <optional>
#include <vector>

namespace trust {

struct AstCallGraph {
    std::vector<const FuncDecl*> nodes;
    std::vector<std::vector<std::size_t>> adj;

    /// Компоненты сильной связности в обратном топопорядке (callee раньше caller). Считаются ОДИН
    /// раз на граф (memo): сходимость обеих решёток и признак рекурсии используют один результат
    /// (без повторного Tarjan над тем же графом).
    [[nodiscard]] const std::vector<std::vector<std::size_t>>& components() const {
        if (!m_components.has_value()) {
            std::vector<std::vector<int>> intAdj(adj.size());
            for (std::size_t i = 0; i < adj.size(); ++i) {
                for (const std::size_t to : adj[i]) {
                    intAdj[i].push_back(static_cast<int>(to));
                }
            }
            std::vector<std::vector<std::size_t>> result;
            for (const std::vector<int>& component : utils::stronglyConnectedComponents(static_cast<int>(adj.size()), intAdj)) {
                std::vector<std::size_t> indices;
                indices.reserve(component.size());
                for (const int node : component) {
                    indices.push_back(static_cast<std::size_t>(node));
                }
                result.push_back(std::move(indices));
            }
            m_components = std::move(result);
        }
        return *m_components;
    }

    /// Рекурсивна ли функция: SCC из >1 узла (взаимная) или self-loop (прямая).
    [[nodiscard]] std::vector<bool> recursiveFlags() const {
        std::vector<bool> flags(adj.size(), false);
        for (const std::vector<std::size_t>& component : components()) {
            const std::size_t head = component.front();
            const bool selfLoop = component.size() == 1 && std::find(adj[head].begin(), adj[head].end(), head) != adj[head].end();
            if (component.size() > 1 || selfLoop) {
                for (const std::size_t node : component) {
                    flags[node] = true;
                }
            }
        }
        return flags;
    }

  private:
    mutable std::optional<std::vector<std::vector<std::size_t>>> m_components;
};

} // namespace trust
