// Runtime backend plugin: the SMT/solver backend (libtrust-smt.so).
#include "pipeline/backend/backend_abi.hpp"

#include "pipeline/backend/artifact_writer.hpp"
#include "pipeline/backend/backend_stage_id.hpp"
#include "session/run_services.hpp"
#include "solver/smt_ast.hpp"
#include "solver/smt_printer.hpp"
#include "solver/solver.hpp"
#include "solver/trust_to_smt.hpp"
#include "utils/utils.hpp"

#include <cstdint>
#include <filesystem>
#include <iterator>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace trust::backend {

namespace {

bool smtGenerate(const RunServices& services, const HirModule& hir, const flow::MirModule& mir, analysis::BehavioralModes modes, solver::SmtScript& out) {
    solver::TrustToSmt bridge(services, modes);
    auto script = bridge.generate(hir, mir);
    if (!script) {
        return false;
    }
    out = std::move(*script);
    return true;
}

std::string smtPrint(const solver::SmtScript& script) {
    return solver::SmtPrinter::printScript(script);
}

std::string smtMap(const RunServices& services, const solver::SmtScript& script, std::string_view smt2_text) {
    return solver::SmtPrinter::buildSmt2Map(services, script, smt2_text);
}

solver::SolverResult solverRun(const solver::SmtScript& script, std::vector<std::pair<std::string, std::string>>* model, solver::VerificationReport* report) {
    auto solver = solver::createSolver();
    return solver::runScript(*solver, script, model, report);
}

/// Версия исполнителя — факт плагина (host не дублирует его макросом).
const char* solverName() {
#ifdef TRUST_HAS_Z3
    return "z3";
#else
    return "none";
#endif
}

/// Записать `.smt2` и `.smt2.map` по пути цели (тело стадии `Solver`) через host-сервис записи ([artifacts.source-map]).
bool saveSmtFile(const SmtTarget& target, const solver::SmtScript& script, const RunServices& services) {
    const std::string smt2 = smtPrint(script);
    if (!writeTextArtifact(target.path, smt2, "SMT-LIB 2 file")) {
        return false;
    }
    std::filesystem::path mapPath = target.path;
    mapPath += ".map";
    return writeTextArtifact(mapPath, smtMap(services, script, smt2), "SMT-LIB 2 map");
}

/// Тело стадии `Solver` ([backend.boundary-by-tool]): генерация SMT-плана и запись `.smt2`/`.smt2.map` по запросу.
StageOutcome runSolverPluginStage(StageId kind, BackendServices& services, const BackendRequest& req, StageOutputs& out) {
    EXPECT(kind == StageId::Solver && "smt plugin stage runner invoked for a foreign stage");
    const HirModule& hir = req.ctx.requireHir();
    const flow::MirModule& mir = req.ctx.requireMir();

    solver::SmtScript script;
    if (!smtGenerate(services.services, hir, mir, req.ctx.modes, script)) {
        return StageOutcome::Error;
    }
    out.smt = SmtArtifact{std::move(script), /*saved=*/false};
    if (out.smt->script.commands.empty()) {
        return StageOutcome::NoWork;
    }
    const SmtTarget* smtTarget = req.slotOrNull<&BackendRequest::smt>();
    const std::filesystem::path outPath = smtTarget != nullptr ? smtTarget->path : std::filesystem::path{};
    if (outPath.empty()) {
        return StageOutcome::Done;
    }
    out.smt->saved = saveSmtFile(SmtTarget{outPath}, out.smt->script, services.services);
    return out.smt->saved ? StageOutcome::Done : StageOutcome::Error;
}

void fillSmtAbi(BackendAbi& abi) {
    static const SmtOps ops{&solverRun, &solverName};
    abi.runStage = &runSolverPluginStage;
    abi.roleOps.smt = &ops;
}

} // namespace

TRUST_BACKEND_PLUGIN_ENTRY(Smt, fillSmtAbi)

} // namespace trust::backend
