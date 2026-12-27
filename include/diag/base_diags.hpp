#pragma once

// Базовые (diag-владение) диагностики, общие для нескольких компонентов:
//   - Deprecated - диагностика использования устаревших возможностей;
//   - ParseError - "синтаксическая"/ошибка определения, используется и transpiler, и types.
// Регистрируются в diag/registry.cpp (applyRegisteredDiagnostics).
// Единственный источник данных - список ниже; TRUST_DIAG_SET генерирует enum и ADL-доступы.

#include "diag/diag_set.hpp"

#define DIAG_BASE_LIST(M)                                                                                                                                  \
    M(Deprecated, "deprecated", Warning, "Use of a deprecated feature", WG_Wall | WG_Wextra | WG_Wdeprecated)                                              \
    M(ParseError, "parse-error", Error, "Syntax error in the source", WG_None)                                                                             \
    M(UnknownAttribute, "unknown-attributes", Error, "Unknown attribute name in @[...@] (severity; silence with -Wunknown-attributes=ignore)", WG_None)    \
    M(StackCheckFnSymbol, "stack-check-fn-symbol", Warning,                                                                                                \
      "Function name in --stack-check-functions / stack-check list is not declared in this translation unit; assuming an external linker symbol", WG_None) \
    M(NoSigil, "sigil", Warning, "Missing sigil (@, $, ...)", WG_Wpedantic)

TRUST_DIAG_SET(trust::diag, DiagId, DIAG_BASE_LIST)

#undef DIAG_BASE_LIST

// Error-коды компоненты diag (модель Clang/Rust: стабильный id, severity фиксирована `Error`,
// НЕ `-W`-опция, не подавляемы). Эмиссия — `DiagnosticEngine::reportError`.
#define DIAG_BASE_ERROR_LIST(M)                             \
    M(DuplicateOption, 19000, "duplicate option name '{}'") \
    M(DuplicateFlag, 19001, "duplicate flag name '{}'")     \
    M(UnknownOption, 19002, "unknown option '{}'")          \
    M(UnknownOption3, 19003, "unknown option '-W{}'")       \
    M(UnknownStatus, 19004, "unknown status '{}'")          \
    M(InvalidFlag, 19005, "invalid value '{}' for option '-W{}'")

TRUST_ERROR_SET(trust::diag, ErrorId, DIAG_BASE_ERROR_LIST)

#undef DIAG_BASE_ERROR_LIST
