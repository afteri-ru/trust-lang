#pragma once

// Error-коды компоненты module_loader (модель Clang/Rust: стабильный id, severity фиксирована
// `Error`, НЕ `-W`-опция). Эмиссия — `DiagnosticEngine::reportError`. Заголовок internal-зоны
// `loader`: набор используется только внутри компоненты module_loader.

#include "diag/diag_set.hpp"

#define MODULE_LOADER_ERROR_LIST(M)                                                                                    \
    M(ReexportNot, 13000, "re-export import is allowed only at the top level of the file interface")                   \
    M(NonPublic, 13001, "non-public block ('{}') is not allowed in the file interface")                                \
    M(MalformedInterface, 13002, "internal: malformed file interface block")                                           \
    M(InterfaceBlock, 13003, "internal: file interface block was not parsed")                                          \
    M(InterfaceDecl, 13004, "'{}' is declared in the file interface but not defined in this file")                     \
    M(ModuleHeader, 13005, "{}")                                                                                       \
    M(InvalidModule, 13006, "invalid module header '{}'")                                                              \
    M(ModulePath, 13007, "cannot compute module path relative to scope root '{}'")                                     \
    M(ModuleHeaderPath, 13008, "module header '{}' does not match path (expected '{}')")                               \
    M(MissingModule, 13009, "module file '{}' has no module header; expected '<path>;' as the first significant line") \
    M(ModuleName, 13010, "module paths '{}' and '{}' produce the same @_MODULE_NAME_ '{}'; rename one of them")        \
    M(InvalidProgramStem, 13011, "invalid module name '{}': must start with a lowercase latin letter and match [a-z0-9_] (lowercase letters, digits, '_'; '_' not first/last)")

TRUST_ERROR_SET(trust::module_loader, ErrorId, MODULE_LOADER_ERROR_LIST)

#undef MODULE_LOADER_ERROR_LIST

// Warning-диагностика компоненты module_loader (класс warnings: id = `-W`-опция, подавляема).
#define MODULE_LOADER_DIAG_LIST(M)                                               \
    M(NamespaceAliasNotExported, "module-namespace-alias-not-exported", Warning, \
      "A namespace alias targets a namespace area and is not exported to importers", WG_None)

TRUST_DIAG_SET(trust::module_loader, DiagId, MODULE_LOADER_DIAG_LIST)

#undef MODULE_LOADER_DIAG_LIST
