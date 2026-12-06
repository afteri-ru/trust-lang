#pragma once

// Error-коды компоненты lsp (модель Clang/Rust: стабильный id, severity фиксирована `Error`,
// НЕ `-W`-опция). Эмиссия — `DiagnosticEngine::reportError`. Заголовок internal-зоны `services`:
// набор используется только внутри компоненты lsp.

#include "diag/diag_set.hpp"

#define LSP_ERROR_LIST(M)                                                                                        \
    M(InvalidAnalysis, 16000, "invalid analysis options in shebang: {}") \
    M(InternalAnalysis, 16001, "internal analysis error: {}")

TRUST_ERROR_SET(trust::lsp, ErrorId, LSP_ERROR_LIST)

#undef LSP_ERROR_LIST
