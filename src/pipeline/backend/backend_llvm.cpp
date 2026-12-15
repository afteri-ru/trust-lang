// LLVM stage: HIR -> LLVM IR -> object via the `llvmgen` facade; embedded C++ is rejected by llvmgen.
// Fail-closed diagnostics are owned by llvmgen (`llvmgen::DiagId`).
#include "pipeline/backend/stages.hpp"

#include "llvmgen/diag.hpp"
#include "llvmgen/llvmgen.hpp"
#include "location/module_name.hpp"
#include "module_loader/module_loader.hpp"
#include "session/run_services.hpp"
#include "target/target.hpp"
#include "utils/error.hpp"

#include <string>
#include <utility>

namespace trust {
namespace backend {

bool llvmStageRequested(const BackendRequest& req) noexcept {
    return req.llvm.has_value();
}

StageOutcome runLlvmStage(BackendServices& services, const BackendRequest& req, StageOutputs& out) {
    EXPECT(req.hir != nullptr && "llvm stage requires HIR");
    EXPECT(req.llvm.has_value() && "llvm stage requested without LlvmTarget");
    EXPECT(req.target != nullptr && "llvm stage requires the target contract");
    const std::string triple(req.target->effectiveTriple());
    const std::string entry_name = moduleEntryIdent(services.loader.moduleLogicalName(req.mainModuleIndex));
    llvmgen::EmitResult emitted = llvmgen::emitIr(*req.hir, services.services, entry_name, triple);
    if (!emitted.ok) {
        return StageOutcome::Error;
    }
    LlvmArtifact artifact;
    artifact.ir = emitted.ir;
    if (!req.llvm->objectPath.empty()) {
        std::string error;
        if (!llvmgen::emitObject(artifact.ir, triple, req.llvm->objectPath.string(), error)) {
            services.services.report(MapperRange{}, llvmgen::DiagId::Codegen, "{}", error);
            return StageOutcome::Error;
        }
        artifact.objectPath = req.llvm->objectPath;
    }
    out.llvm = std::move(artifact);
    return services.services.diag().errorCount() > 0 ? StageOutcome::Error : StageOutcome::Done;
}

} // namespace backend
} // namespace trust
