#pragma once

// Error-коды компоненты ast (единый формат: стабильный id, severity фиксирована Error, не -W).
// Эмиссия — DiagnosticEngine::reportError. Internal-зона nodes.
#include "diag/diag_set.hpp"

#define AST_ERROR_LIST(M)                                                                                                                                     \
    M(AstType, 10000, "a type cannot be assigned; use '::-' to declare a second name for an existing type: ':A ::- T;'")                                      \
    M(AstAssignment, 10001, "assignment from a module reference is not a declaration; use ':-' for a name alias: 'name :- target;'")                          \
    M(AstAttribute, 10002, "attribute '{}' has mismatched parameters")                                                                                        \
    M(AstCapturing, 10003, "capturing the receiver ('$0') in a lambda is not supported")                                                                      \
    M(AstCatch, 10004, "catch binding '{}' cannot declare a native name: use a trust identifier")                                                             \
    M(AstCheck, 10005, "@_CHECK_AREA_: unknown attribute '{}'")                                                                                               \
    M(AstConstruct, 10006, "construct '{}' is not implemented")                                                                                               \
    M(AstControl, 10007, "control transfer (return/throw/break/continue) is not allowed in a finally block")                                                  \
    M(AstExpected, 10008, "expected attribute name")                                                                                                          \
    M(AstFormat, 10009, "format call on a TChar string literal is not supported: std::format accepts only StrChar/StrWChar format strings")                   \
    M(AstFormatCall, 10010, "format call on a UTF-16 string literal is not supported: std::format accepts only StrChar/StrWChar format strings")              \
    M(AstFormatCallOn, 10011, "format call on a UTF-32 string literal is not supported: std::format accepts only StrChar/StrWChar format strings")            \
    M(AstFormatCallOnUtf8, 10012, "format call on a UTF-8 string literal is not supported: std::format accepts only StrChar/StrWChar format strings")         \
    M(AstImmutable, 10013, "Immutable qualifier '^' is not applicable in block labels or namespaces")                                                         \
    M(AstInit, 10014, "init-capture '[name = expr]' is not supported; declare the variable first and capture it by value '[name]'")                           \
    M(AstInvalid, 10015, "invalid inheritance access marker '{}' (expected '::' (public), '_::' (protected), '__::' (private))")                              \
    M(AstInvalidMember, 10016, "invalid member access marker '{}' (expected '::' (public), '_::' (protected), '__::' (private))")                             \
    M(AstLambda, 10017, "lambda capture '{}' uses a local-reference sigil; write the plain variable name")                                                    \
    M(AstName, 10018, "name alias must not repeat the signature; write 'name :- target;' (the target overload set is used)")                                  \
    M(AstNameAlias, 10019, "name alias requires a name on the left and a target on the right")                                                                \
    M(AstNative, 10020, "native class '{}' requires a '%'-prefixed C++ name on the right: 'Name ::= %cpp {{ ... }};'")                                        \
    M(AstNativeExport, 10021, "native export is applicable only to a free function or variable; '{}' does not publish a C/C++ symbol")                        \
    M(AstNativeExportIs, 10022, "native export is not applicable to a lambda: the exported C/C++ symbol must be a named free function")                       \
    M(AstNativeExportOf, 10023, "native export of a template declaration is not supported: the exported C/C++ symbol must be concrete")                       \
    M(AstNativeExportRequires, 10024, "native export '{}' requires a definition (function body / variable initializer)")                                      \
    M(AstNativeExportRequiresNon, 10025, "native export requires a non-empty C/C++ symbol name argument: '@[export(\"name\")@]'")                             \
    M(AstNativeName, 10026, "native name '{}' cannot be declared: a declaration creates a trust identifier only; {}")                                         \
    M(AstNativeNameCannot, 10027, "native name '{}' cannot be declared: a declaration creates a trust identifier only; declare the trust name on the left")   \
    M(AstNativeNameCannotBe, 10028, "native name '{}' cannot be declared: a destructuring declaration creates trust identifiers only")                        \
    M(AstNativeNameIs, 10029, "native name is set twice: by the right-hand side ':= %name ...' and by '@[export(\"{}\")@]'")                                  \
    M(AstNativeReference, 10030,                                                                                                                              \
      "native reference '{}' is not allowed: use the trust name of the declared entity (declare the native name on the entity: ':= %cpp ...' or "             \
      "'@[export(\"name\")@]')")                                                                                                                              \
    M(AstOperator, 10031, "operator '{}' is not implemented")                                                                                                 \
    M(AstOptional, 10032, "optional marker is not allowed on a catch binding")                                                                                \
    M(AstOptionalMarker, 10033, "optional marker is not allowed on a destructuring target")                                                                   \
    M(AstOptionalMarkerIs, 10034, "optional marker is not allowed on a lambda capture")                                                                       \
    M(AstOptionalMarkerIsNot, 10035, "optional marker is not allowed on a list element")                                                                      \
    M(AstOptionalMarkerIsNotAllowed, 10036, "optional marker is not allowed on a type argument")                                                              \
    M(AstOptionalMarkerIsNotAllowedOn, 10037, "optional marker is not allowed on a type parameter")                                                           \
    M(AstOptionalMarkerIsNotAllowedOnWith, 10038, "optional marker is not allowed on a 'with' binding")                                                       \
    M(AstReference, 10039, "reference capture in 'with' is not implemented yet")                                                                              \
    M(AstReferenceCapture, 10040, "reference capture marker '{}' is not supported; smart handles are captured by value '[name]'")                             \
    M(AstReferenceCaptureRequires, 10041, "reference capture requires a plain variable name: write '[&name]'")                                                \
    M(AstSpread, 10042,                                                                                                                                       \
      "spread '...' requires multiple destructuring targets (e.g. 'a, b := ... source;'); single-target 'x := ... source;' is not supported")                 \
    M(AstTrust, 10043, "trust-condition is only allowed at a declaration (':='/':='), not after '[]='")                                                       \
    M(AstTypeAlias, 10044, "type alias requires a type sigil on the left: write ':A ::- T;' (use ':-' to alias a name)")                                      \
    M(AstTypeAliasUses, 10045, "type alias uses '::-': write ':A ::- T;' (the ':-' operator aliases a name, not a type)")                                     \
    M(AstTyped, 10046, "typed lambda capture '[name:Type]' is not supported; capture a declared variable by value '[name]'")                                  \
    M(AstUnknown, 10047, "unknown attribute '{}'")                                                                                                            \
    M(AstUnsupported, 10048, "unsupported lambda capture; only a plain variable name '[name]' or a reference capture '[&name]' is allowed")                   \
    M(AstVariable, 10049, "variable '{}' cannot forward an alias with '...'; use ':-' for a name alias")                                                      \
    M(AstWith, 10050, "'with' binding '{}' cannot declare a native name: use a trust identifier")                                                             \
    M(AstFunctionBody, 10051,                                                                                                                                 \
      "a function body must be a block (wrap statements in braces); a bare expression body 'f(): T := <expr>;' or a top-level embed is not allowed -- place " \
      "it inside the block")                                                                                                                                  \
    M(AstMemberVisibilitySemicolon, 10052,                                                                                                                    \
      "expected ';' after the class-body visibility marker '{}' (a visibility marker is a standalone member: write '::;' / '_::;' / '__::;', otherwise it "   \
      "merges with the next member name and changes its meaning)")

TRUST_ERROR_SET(trust::ast, ErrorId, AST_ERROR_LIST)

#undef AST_ERROR_LIST
