#pragma once

// LLVM-backend severity diagnostics (owner: llvmgen).
// `Unsupported`: a construct passed frontend analysis but is not representable by the backend
// (embedded C++, source-level attributes, non-scalar subset) — fail-closed ([diag.fail-closed]).
// `Codegen`: internal code-generation failure (IR verification, runtime symbol mangling, object emission).
#include "diag/diag_set.hpp"
#include "diag/severity.hpp"

#define LLVMGEN_DIAG_LIST(M)                                                                             \
    M(Unsupported, "llvm-unsupported", Error, "Construct is not supported by the LLVM backend", WG_None) \
    M(Codegen, "llvm-codegen", Error, "LLVM backend code generation failed", WG_None)

TRUST_DIAG_SET(trust::llvmgen, DiagId, LLVMGEN_DIAG_LIST)

// Registration hook for the static registrar (reuses the same list).
#define LLVMGEN_DG_ADD_OPT(NAME, cli, sev, help, grp) opts.add(trust::llvmgen::DiagId::NAME);
