// Runtime backend plugin: the native LLVM backend (libtrust-llvm.so).
//
// Contains the llvmgen TUs (HIR lowering + the LLVM/Clang implementation) plus this entry. Project
// symbols resolve from the host at load time; LLVM/Clang are linked into the plugin.
#include "pipeline/backend/backend_abi.hpp"

#include "llvmgen/diag.hpp"
#include "llvmgen/llvmgen.hpp"
#include "location/module_name.hpp"
#include "module_api/module_resolver.hpp"
#include "pipeline/backend/backend_stage_id.hpp"
#include "session/run_services.hpp"
#include "target/target.hpp"

#include <cstdint>
#include <iterator>
#include <string>
#include <utility>

namespace trust::backend {

namespace {

StageOutcome runLlvmPluginStage(StageId kind, BackendServices& services, const BackendRequest& req, StageOutputs& out) {
    EXPECT(kind == StageId::Llvm && "llvm plugin stage runner invoked for a foreign stage");
    const HirModule& hir = req.ctx.requireHir();
    const LlvmTarget& llvmTarget = req.requireSlot<&BackendRequest::llvm>("llvm stage requested without LlvmTarget");
    const TargetContract& target = services.services.target();
    const std::string triple(target.effectiveTriple());
    const ModuleResolver* resolver = services.services.moduleResolver();
    EXPECT(resolver != nullptr && "llvm stage requires the module resolver");
    const std::string entry_name = moduleEntryIdent(resolver->moduleLogicalName(req.ctx.mainModuleIndex));
    llvmgen::EmitResult emitted = llvmgen::emitIr(hir, services.services, entry_name, triple);
    if (!emitted.ok) {
        return StageOutcome::Error;
    }
    LlvmArtifact artifact;
    artifact.ir = emitted.ir;
    if (!llvmTarget.objectPath.empty()) {
        std::string error;
        if (!llvmgen::emitObject(artifact.ir, triple, llvmTarget.objectPath.string(), error)) {
            services.services.report(MapperRange{}, llvmgen::DiagId::Codegen, "{}", error);
            return StageOutcome::Error;
        }
        artifact.objectPath = llvmTarget.objectPath;
    }
    out.llvm = std::move(artifact);
    return services.services.diag().errorCount() > 0 ? StageOutcome::Error : StageOutcome::Done;
}

/// Заполнение дескриптора плагина: единый вход стадии `Llvm` ([backend.boundary-by-tool]).
void fillLlvmAbi(BackendAbi& abi) {
    abi.runStage = &runLlvmPluginStage;
}

} // namespace

TRUST_BACKEND_PLUGIN_ENTRY(Llvm, fillLlvmAbi)

} // namespace trust::backend
