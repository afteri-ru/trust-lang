#pragma once

// Топологический порядок модулей пакета по фактическим импортам: зависимость идёт до зависимого.
// Порядок детерминирован: среди готовых модулей первым идёт не-главный, затем меньший индекс.
// Цикл импорта сюда доходить не должен (загрузчик диагностирует его прежде) — FAULT (fail-closed).

#include "utils/error.hpp"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace trust {

struct ModuleOrderNode {
    std::uint32_t index = 0;
    bool isMain = false;
    std::vector<std::uint32_t> dependencies; ///< индексы модулей-зависимостей (любой порядок, дубли допустимы)
};

[[nodiscard]] inline std::vector<std::uint32_t> topologicalModuleOrder(const std::vector<ModuleOrderNode>& nodes) {
    std::vector<std::uint32_t> ordered;
    ordered.reserve(nodes.size());
    if (nodes.size() <= 1) {
        for (const ModuleOrderNode& node : nodes) {
            ordered.push_back(node.index);
        }
        return ordered;
    }
    std::unordered_map<std::uint32_t, std::size_t> positionOf;
    for (std::size_t i = 0; i < nodes.size(); ++i) {
        positionOf[nodes[i].index] = i;
    }
    std::vector<std::vector<std::size_t>> dependencies(nodes.size());
    for (std::size_t i = 0; i < nodes.size(); ++i) {
        for (const std::uint32_t dep : nodes[i].dependencies) {
            const auto it = positionOf.find(dep);
            if (it == positionOf.end() || it->second == i) {
                continue;
            }
            auto& list = dependencies[i];
            if (std::find(list.begin(), list.end(), it->second) == list.end()) {
                list.push_back(it->second);
            }
        }
    }
    std::vector<bool> emitted(nodes.size(), false);
    while (ordered.size() < nodes.size()) {
        std::optional<std::size_t> chosen;
        for (std::size_t i = 0; i < nodes.size(); ++i) {
            if (emitted[i]) {
                continue;
            }
            bool ready = true;
            for (const std::size_t dep : dependencies[i]) {
                if (!emitted[dep]) {
                    ready = false;
                    break;
                }
            }
            if (!ready) {
                continue;
            }
            if (!chosen.has_value() || nodes[i].isMain < nodes[*chosen].isMain ||
                (nodes[i].isMain == nodes[*chosen].isMain && nodes[i].index < nodes[*chosen].index)) {
                chosen = i;
            }
        }
        if (!chosen.has_value()) {
            std::string remaining;
            for (std::size_t i = 0; i < nodes.size(); ++i) {
                if (!emitted[i]) {
                    if (!remaining.empty()) {
                        remaining += ", ";
                    }
                    remaining += std::to_string(nodes[i].index);
                }
            }
            FAULT("module import graph has a cycle: cannot order modules [{}]", remaining);
        }
        emitted[*chosen] = true;
        ordered.push_back(nodes[*chosen].index);
    }
    return ordered;
}

} // namespace trust
