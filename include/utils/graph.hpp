#pragma once

// Общий алгоритм над ориентированным графом: компоненты сильной связности (Tarjan) по индексам
// вершин. Используется анализами над графом вызовов/полей вместо самодельных DFS по указателям.

#include <algorithm>
#include <cstddef>
#include <functional>
#include <vector>

namespace trust::utils {

/// Компоненты сильной связности (Tarjan). Вершины одной компоненты взаимно достижимы (каждая
/// лежит на цикле). Возвращаются в порядке завершения обхода: если есть ребро из компоненты A в B
/// (A≠B), то B идёт РАНЬШЕ A — то есть обратный топологический порядок (потомок раньше предка).
[[nodiscard]] inline std::vector<std::vector<int>> stronglyConnectedComponents(int n, const std::vector<std::vector<int>>& adj) {
    std::vector<int> num(static_cast<std::size_t>(n), -1);
    std::vector<int> low(static_cast<std::size_t>(n), 0);
    std::vector<bool> onStack(static_cast<std::size_t>(n), false);
    std::vector<int> stack;
    std::vector<std::vector<int>> components;
    int counter = 0;
    std::function<void(int)> strongconnect = [&](int v) {
        num[static_cast<std::size_t>(v)] = low[static_cast<std::size_t>(v)] = counter++;
        stack.push_back(v);
        onStack[static_cast<std::size_t>(v)] = true;
        for (const int w : adj[static_cast<std::size_t>(v)]) {
            if (num[static_cast<std::size_t>(w)] == -1) {
                strongconnect(w);
                low[static_cast<std::size_t>(v)] = std::min(low[static_cast<std::size_t>(v)], low[static_cast<std::size_t>(w)]);
            } else if (onStack[static_cast<std::size_t>(w)]) {
                low[static_cast<std::size_t>(v)] = std::min(low[static_cast<std::size_t>(v)], num[static_cast<std::size_t>(w)]);
            }
        }
        if (low[static_cast<std::size_t>(v)] == num[static_cast<std::size_t>(v)]) {
            std::vector<int> component;
            int w = 0;
            do {
                w = stack.back();
                stack.pop_back();
                onStack[static_cast<std::size_t>(w)] = false;
                component.push_back(w);
            } while (w != v);
            components.push_back(std::move(component));
        }
    };
    for (int i = 0; i < n; ++i) {
        if (num[static_cast<std::size_t>(i)] == -1) {
            strongconnect(i);
        }
    }
    return components;
}

} // namespace trust::utils
