// LLVM backend facade (public API).
// Native lowering from HIR via llvm::IRBuilder; embedded C++ is not supported and is reported
// as a fail-closed diagnostic. Name mangling for the C++-ABI runtime uses Clang MangleContext;
// the target triple comes from the run's target contract (no second host computation).
#pragma once

#include "ir/hir_module.hpp"

#include <optional>
#include <string>
#include <string_view>

namespace trust {
struct RunServices;
}

namespace trust::llvmgen {

/// Result of lowering HIR to textual LLVM IR. `ok == false` means a diagnostic was reported
/// through `RunServices` (fail-closed); `error` is empty when the diagnostic carries the reason.
struct EmitResult {
    bool ok = false;
    std::string ir;
    std::string error;
};

/// Lower the reachable entry function (plus the `main` wrapper) from HIR to textual LLVM IR.
/// `triple` is the effective target triple from the target contract.
[[nodiscard]] EmitResult emitIr(const HirModule& hir, const RunServices& services, std::string_view entryFunctionName, std::string_view triple);

/// Parse textual LLVM IR and emit an object file to `outputPath` using `llvm::TargetMachine`.
/// Returns false and fills `error` on failure (the caller reports the diagnostic).
[[nodiscard]] bool emitObject(const std::string& irText, const std::string& triple, const std::string& outputPath, std::string& error);

/// Mangled C++ name of the free function `functionName` declared in `declaration` (C++ source).
/// Returns nullopt when Clang cannot parse the declaration or mangle the function (no ICE).
[[nodiscard]] std::optional<std::string> mangleFunction(std::string_view declaration, std::string_view functionName, std::string_view triple);

} // namespace trust::llvmgen
