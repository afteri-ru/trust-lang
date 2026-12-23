#include "pipeline/modules/diag.hpp"

// Стадия `Verify`: собирает обязательства из плана SMT-бэкенда, исполняет решатель и пишет
// сертификат `*.trustcert`. Гейт `--verify=all`: непроверенное обязательство — ошибка.
// Тело стадии живёт в host: она строит отчёт/сертификат домена `verify` и исполняет решатель через
// ABI плагина (`SmtOps`, [backend.boundary-by-tool]).
#include "pipeline/backend/stages.hpp"

#include "pipeline/backend/artifact_writer.hpp"
#include "pipeline/backend/backend_plugin.hpp"
#include "session/run_services.hpp"
#include "solver/solver.hpp"
#include "utils/error.hpp"
#include "utils/utils.hpp"
#include "verify/certificate.hpp"
#include "verify/proof_backend.hpp"

#include <algorithm>
#include <fstream>
#include <string>
#include <vector>

namespace trust {
namespace backend {

namespace {

/// Вид обязательства слоя доказательств по виду цели SMT-плана.
verify::ObligationKind mapObligationKind(solver::VcObligationKind kind) noexcept {
    switch (kind) {
    case solver::VcObligationKind::kInvariantEstablishment:
    case solver::VcObligationKind::kInvariantPreservation:
        return verify::ObligationKind::Invariant;
    case solver::VcObligationKind::kPost:
    case solver::VcObligationKind::kAssert:
    case solver::VcObligationKind::kCallPre:
    case solver::VcObligationKind::kTypeAssert:
        return verify::ObligationKind::Contract;
    }
    return verify::ObligationKind::Contract;
}

/// Статус обязательства по вердикту решателя для цели.
verify::ProofStatus mapProofStatus(solver::SolverResult result) noexcept {
    switch (result) {
    case solver::SolverResult::kUnsat:
        return verify::ProofStatus::Proved;
    case solver::SolverResult::kSat:
        return verify::ProofStatus::Failed;
    case solver::SolverResult::kUnknown:
    case solver::SolverResult::kUnsupported:
    case solver::SolverResult::kError:
        return verify::ProofStatus::Unknown;
    }
    return verify::ProofStatus::Unknown;
}

/// Путь исходника для сертификата: единственный источник — карта исходников прогона (sourcemap).
/// Run-внутренний `FileIdx` в артефакт не попадает ([determinism.reproducibility]/[fact.identity]).
class SourceMapSiteNames final : public verify::SiteNameResolver {
  public:
    explicit SourceMapSiteNames(const SourceMapWriter& map) noexcept
    : m_map(map) {}

    [[nodiscard]] std::string pathOf(MapperRange range) const override { return std::string(m_map.filename(range.begin)); }

  private:
    const SourceMapWriter& m_map;
};

} // namespace

StageOutcome runVerifyStage(StageId kind, BackendServices& services, const BackendAbi* plugin, const BackendRequest& req, StageOutputs& out) {
    EXPECT(kind == StageId::Verify && "verify stage body invoked for a non-verify stage");
    const VerifyTarget& verifyTarget = req.requireSlot<&BackendRequest::verify>("verify stage requested without VerifyTarget");

    // План целей строит стадия `Solver` (плагин libtrust-smt.so); модель обязательств и отчёт — `verify`.
    // Повторная генерация запрещена: стадия `Verify` читает артефакт `Solver` (единый владелец плана, [fact.owner]/[backend.boundary-by-tool]).
    EXPECT(out.smt.has_value() && "verify stage requires the Solver stage output");
    const solver::SmtScript& script = out.smt->script;
    const SmtOps* opsPtr = backendOps<SmtOps>(plugin);
    EXPECT(opsPtr != nullptr && "verify stage requires the SMT backend operations");
    const SmtOps& ops = *opsPtr;

    std::vector<verify::Obligation> obligations;
    std::vector<verify::ProofResult> results;
    std::string solver_result_note;

    if (!script.commands.empty()) {
        solver::VerificationReport vc_report;
        const solver::SolverResult overall = ops.solverRun(script, /*model=*/nullptr, &vc_report);
        if (overall == solver::SolverResult::kError) {
            // Внутренняя ошибка кодирования/исполнения — не «непроверено», а отказ стадии.
            trust::errs() << "error: proof backend failed to execute the verification plan\n";
            return StageOutcome::Error;
        }
        solver_result_note = std::string(solver::SolverResult::kUnknown == overall ? "unknown" : "executed");
        for (const solver::VcCheckResult& check : vc_report.checks) {
            verify::Obligation obligation;
            obligation.kind = check.kind.has_value() ? mapObligationKind(*check.kind) : verify::ObligationKind::Contract;
            obligation.site = check.srcRange;
            obligation.goal = "verification condition";
            obligation.assumptions.emplace_back("contract axioms of other functions");
            obligations.push_back(std::move(obligation));

            verify::ProofResult result;
            result.status = mapProofStatus(check.result);
            result.model = check.model;
            results.push_back(std::move(result));
        }
    }

    // Цели вне области проверки: VC пропускается, но обязательство ОСТАЁТСЯ в отчёте.
    for (std::size_t i = 0; i < script.outsideEnvelopeCount; ++i) {
        verify::Obligation obligation;
        obligation.kind = verify::ObligationKind::Contract;
        obligation.goal = "verification condition (outside envelope)";
        obligation.envelope = "outside verification envelope (loop without invariant/unroll)";
        obligations.push_back(std::move(obligation));

        verify::ProofResult result;
        result.status = verify::ProofStatus::Envelope;
        results.push_back(std::move(result));
    }

    const verify::ProofReport report = verify::makeProofReport(backendLabel(plugin->id), ops.solverName(), obligations, std::move(results));

    if (!verifyTarget.certificatePath.empty()) {
        std::vector<verify::CertificateEntry> entries;
        entries.reserve(obligations.size());
        for (std::size_t i = 0; i < obligations.size(); ++i) {
            entries.push_back(verify::CertificateEntry{obligations[i], report.results[i].status});
        }
        const SourceMapSiteNames sites(services.services.source());
        const std::string certificate = verify::composeCertificate(verifyTarget.inputHash, report.tool, report.version, entries, sites);
        if (!writeTextArtifact(verifyTarget.certificatePath, certificate, "proof certificate")) {
            return StageOutcome::Error;
        }
    }

    if (!report.allProved()) {
        // Гейт: непроверенное обязательство — ошибка, а не тихий пропуск.
        std::size_t unproven = 0;
        for (std::size_t i = 0; i < obligations.size(); ++i) {
            const verify::ProofStatus status = report.results[i].status;
            if (status == verify::ProofStatus::Proved) {
                continue;
            }
            ++unproven;
            const std::string reason = obligations[i].envelope.value_or(std::string(verify::proofStatusId(status)));
            services.services.diag().reportError(pipeline::ErrorId::ObligationNot, obligations[i].site, reason);
        }
        trust::errs() << "error: --verify=all: " << unproven << " obligation(s) not proved (" << solver_result_note << ")\n";
        return StageOutcome::Error;
    }
    return obligations.empty() ? StageOutcome::NoWork : StageOutcome::Done;
}

} // namespace backend
} // namespace trust
