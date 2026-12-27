#pragma once

// Error-коды компоненты pipeline (модель Clang/Rust: стабильный id, severity фиксирована `Error`,
// НЕ `-W`-опция). Эмиссия — `DiagnosticEngine::reportError`. Заголовок internal-зоны `modules`:
// набор используется только внутри компоненты pipeline.

#include "diag/diag_set.hpp"

#define PIPELINE_ERROR_LIST(M)                                                                                                                                \
    M(ExportedGeneric, 14000,                                                                                                                                 \
      "module declares generic function '{}' without a body: declaration-only form cannot express C++ templates (add a definition in this module)")           \
    M(ExportedName, 14001,                                                                                                                                    \
      "exported name '{}' is defined in multiple modules ({} and {}): generated C++ names are module-independent, so the definitions collide; move one into " \
      "a namespace ('ns:: {{ ... }}')")                                                                                                                       \
    M(OutputFile, 14002, "failed to create output file entry for '{}'")                                                                                       \
    M(WriteCpp, 14003, "failed to write generated C++ file '{}'")                                                                                             \
    M(StdlibUnavailable, 14007, "standard library package could not be prepared: {}")                                                                         \
    M(ExportedComptime, 14004, "exported comptime function '{}' must have a body: the module header publishes its definition")                                \
    M(ObligationNot, 14005, "--verify=all: obligation not proved ({})")                                                                                       \
    M(InternalError, 14006, "{}")

TRUST_ERROR_SET(trust::pipeline, ErrorId, PIPELINE_ERROR_LIST)

#undef PIPELINE_ERROR_LIST
