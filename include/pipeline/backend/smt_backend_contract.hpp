#pragma once

// Контракт SMT-бэкенда (домен solver): целевой/артефактный value-контракт и ролевые операции.

#include "solver/smt_ast.hpp"
#include "solver/solver.hpp"

#include <filesystem>
#include <string>
#include <utility>
#include <vector>

namespace trust::backend {

struct SmtTarget {
    std::filesystem::path path;
};

struct SmtArtifact {
    solver::SmtScript script;
    bool saved = false;
};

/// Операции SMT-инструмента вне стадии (плагин `smt`): исполнение плана и идентичность решателя.
struct SmtOps {
    solver::SolverResult (*solverRun)(const solver::SmtScript&, std::vector<std::pair<std::string, std::string>>* model,
                                      solver::VerificationReport* report) = nullptr;
    /// Версия/идентичность исполнителя («z3» / «none») — факт плагина, не host-макрос.
    const char* (*solverName)() = nullptr;
};

[[nodiscard]] inline bool smtOpsComplete(const SmtOps& ops) noexcept {
    return ops.solverRun != nullptr && ops.solverName != nullptr;
}

} // namespace trust::backend