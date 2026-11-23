#pragma once

// Диагностики компонента syntax (единый источник данных для них).
// TRUST_DIAG_SET генерирует trust::syntax::DiagId + ADL-доступы diagName/diagHelp/...

#include "diag/diag_set.hpp"

#define SYNTAX_DIAG_LIST(M)                                                                                                                                  \
    M(MacroRedefined, "macro-redefined", Warning, "Macro redefined with a different body", WG_None)                                                          \
    M(DslMacroRedefined, "dsl-macro-redefined", Error, "A file cannot redefine or remove a macro defined in the DSL base scope", WG_None)                    \
    M(TrailingDocLine, "trailing-doc-line", Warning, "A trailing documentation comment (///<, ##<) must start on the same line as the documented statement", \
      WG_None)                                                                                                                                               \
    M(MixedEncoding, "mixed-encoding", Warning, "Identifier mixes ASCII and non-ASCII characters", WG_None)

TRUST_DIAG_SET(trust::syntax, DiagId, SYNTAX_DIAG_LIST)

#undef SYNTAX_DIAG_LIST
