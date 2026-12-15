// LLVM stage stub for builds without the native LLVM backend (TRUST_BUILD_LLVM_BACKEND=OFF).
// The `Llvm` row of BACKEND_STAGE_LIST is part of the contract and keeps its slot; its implementation
// is this stub instead of the real lowering. The CLI/driver reject `--backend=llvm` / `--emit-llvm`
// before the pipeline runs (fail-closed), so reaching this stage is a programming error.
// No `llvmgen` include here: the llvmgen component is not part of this build.
#include "pipeline/backend/stages.hpp"

#include "session/run_services.hpp"
#include "utils/error.hpp"

namespace trust {
namespace backend {

bool llvmStageRequested(const BackendRequest& req) noexcept {
    return req.llvm.has_value();
}

StageOutcome runLlvmStage(BackendServices&, const BackendRequest&, StageOutputs&) {
    FAULT("LLVM backend stage requested in a build without the LLVM backend "
          "(rebuild with -DTRUST_BUILD_LLVM_BACKEND=ON)");
}

} // namespace backend
} // namespace trust