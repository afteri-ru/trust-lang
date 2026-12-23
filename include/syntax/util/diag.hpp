#pragma once

// Диагностики компонента syntax (единый источник данных для них).
// TRUST_DIAG_SET генерирует trust::syntax::DiagId + ADL-доступы diagName/diagHelp/...

#include "diag/diag_set.hpp"

#define SYNTAX_DIAG_LIST(M)                                                                                                                                  \
    M(MacroRedefined, "macro-redefined", Warning, "Macro redefined with a different body", WG_None)                                                          \
    M(DslMacroRedefined, "dsl-macro-redefined", Error, "A file cannot redefine or remove a macro defined in the DSL base scope", WG_None)                    \
    M(TrailingDocLine, "trailing-doc-line", Warning, "A trailing documentation comment (///<, ##<) must start on the same line as the documented statement", \
      WG_None)                                                                                                                                               \
    M(LineContinuedNumber, "line-continued-number", Warning, "A numeric literal split across lines has too few digits", WG_None)                             \
    M(MacroMetadataError, "macro-metadata-error", Warning, "Macro registration metadata error (best-effort)", WG_None)                                       \
    M(PragmaWarning, "pragma-warning", Warning, "A user pragma warning message", WG_None)                                                                    \
    M(DebugUnavailable, "debug-unavailable", Warning, "Debug output is not available in a release build", WG_None)                                           \
    M(TypeArgNoSigil, "type-arg-no-sigil", Warning, "A type argument without the type sigil ':'", WG_None)                                                   \
    M(MixedEncoding, "mixed-encoding", Warning, "Identifier mixes ASCII and non-ASCII characters", WG_None)

TRUST_DIAG_SET(trust::syntax, DiagId, SYNTAX_DIAG_LIST)

#undef SYNTAX_DIAG_LIST

// Error-коды компоненты syntax (модель Clang/Rust: стабильный id, severity фиксирована `Error`,
// НЕ `-W`-опция). Эмиссия — `DiagnosticEngine::reportError`.
#define SYNTAX_ERROR_LIST(M)                                                                                                                                   \
    M(MacroNull, 11000, "Macro term is null (internal parser error)")                                                                                          \
    M(MacroNo, 11001, "Macro definition has no body!")                                                                                                         \
    M(MacroEmpty, 11002, "Macro sequence is empty!")                                                                                                           \
    M(MacroMultiple, 11003, "Only one term in a macro can have arguments")                                                                                     \
    M(MacroArg, 11004, "Reuse of argument name!")                                                                                                              \
    M(MacroStatement, 11005, "Statement pattern should be only one!")                                                                                          \
    M(MacroReserved, 11006, "Reserved term name used!")                                                                                                        \
    M(MacroUnexpected, 11007, "Unexpected term in macro!")                                                                                                     \
    M(MacroStatementPattern, 11008, "Statement pattern must be the last term!")                                                                                \
    M(MacroEllipsis, 11009, "The ellipsis can only be the last in the list of arguments!")                                                                     \
    M(MacroPositional, 11010, "Positional arguments must come before named arguments!")                                                                        \
    M(MacroStatementCall, 11011, "The statement macro cannot be a function call!")                                                                             \
    M(MacroMultipleEllipsis, 11012,                                                                                                                            \
      "Macro contains several '$...' (trailing operator '$...' plus another '$...' in brackets) - they collide as '@$...' and cannot be disambiguated. Add a " \
      "terminator lexeme (e.g. '{{') right after the trailing '$...' so it becomes a variadic group with group addressing (@$1.../@$2...) instead of a "       \
      "statement operator")                                                                                                                                    \
    M(MacroFixed, 11013, "The macro has a fixed number of arguments, ellipsis cannot be used!")                                                                \
    M(MacroInvalid, 11014, "Invalid argument number!")                                                                                                         \
    M(MacroArgName, 11015, "Macro argument name not found!")                                                                                                   \
    M(LexemSymbol, 11016, "Symbol '{}' in lexem sequence not allowed!")                                                                                        \
    M(TermNot, 11017, "Term '{}' as {} not a macro!")                                                                                                          \
    M(MacroNot, 11018, "Macro '{}' not found for removal!")                                                                                                    \
    M(MacroOperand, 11019, "Operand '{}' not a macros!")                                                                                                       \
    M(MacroDuplication, 11020, "Macro duplication '{}' and '{}'!")                                                                                             \
    M(MacroRecursive, 11021, "recursive macro '{}' (nesting too deep)")                                                                                        \
    M(MacroError, 11022, "{}")                                                                                                                                 \
    M(MacroIn, 11023, "macro '{}' cannot be used in the file interface: it is defined in a module")                                                            \
    M(IncompleteSyntax, 11024, "Incomplete syntax near '{}' in file {}!")                                                                                      \
    M(IncompleteSyntax25, 11025, "Incomplete syntax near '{}'!")                                                                                               \
    M(IncompleteSyntaxMacro, 11026, "Incomplete syntax (macro buffer)")                                                                                        \
    M(InvalidModule, 11027, "Module name - backslash, underscore, lowercase English letters or number!")                                                       \
    M(ModuleResolved, 11028, "Module '{}' resolved to no files")                                                                                               \
    M(EmptyMacro, 11029, "Empty macro name in delete `@@ @@@@` is not allowed!")                                                                               \
    M(MacroInAttribute, 11030, "macro '{}' is not allowed inside an attribute '@[...@]'")                                                                      \
    M(UnexpectedToken, 11031, "expected one of: {} but found '{}'")                                                                                            \
    M(ParserError, 11032, "{}")                                                                                                                                \
    M(PredefMacro, 11033, "predefined macro '{}' cannot be expanded inside {{% %}} (context/not-implemented)")                                                 \
    M(ContextMacro, 11034, "context macro '{}' cannot be expanded inside {{% %}} (requires analyzer context)")                                                 \
    M(PragmaMacro, 11035, "pragma macro '{}' cannot be used inside {{% %}}")                                                                                   \
    M(PredefMacroNot, 11036, "Predef macro '{}' not implemented!")                                                                                             \
    M(UnknownPragma, 11037, "Unknown pragma '{}'")                                                                                                             \
    M(HygienicArg, 11038, "@_HYGIENIC_ expects exactly one argument!")                                                                                         \
    M(PragmaOption, 11039, "@_OPTION_ expects exactly two arguments!")                                                                                         \
    M(PragmaOptionInvalid, 11040, "Invalid value '{}' for option '{}' in @_OPTION_!")                                                                          \
    M(PragmaOptionUnknown, 11041, "Unknown option '{}' in @_OPTION_!")                                                                                         \
    M(PragmaOptionUnknownStatus, 11042, "Unknown status '{}' in @_OPTION_!")                                                                                   \
    M(PragmaEval, 11043, "{}")                                                                                                                                 \
    M(PragmaFlag, 11044, "{} expects at least one argument (option flag name)!")                                                                               \
    M(PragmaFlagUnknown, 11045, "Unknown option flag '{}' in {}!")                                                                                             \
    M(PragmaFlagSet, 11046, "{} expects exactly three arguments (option flag name, true, false)!")                                                             \
    M(PragmaMessage, 11047, "{}")                                                                                                                              \
    M(PragmaExpected, 11048, "@_PRAGMA_EXPECTED_ expects at least one expected token!")                                                                        \
    M(PragmaTry, 11049, "@_PRAGMA_TRY_CLOSE_ expects exactly one argument (\"|}}\")!")                                                                         \
    M(PragmaTryClose, 11050, "@_PRAGMA_TRY_CLOSE_: invalid closer '{}' (expected \"|}}\")")                                                                    \
    M(PragmaDoc, 11051, "@_PRAGMA_DOC_ expects exactly two arguments (macro name, documentation)!")                                                            \
    M(PragmaDocUnknown, 11052, "@_PRAGMA_DOC_: unknown macro '{}' (no doc to override)")                                                                       \
    M(PragmaFlagName, 11053, "{} expects option flag name!")                                                                                                   \
    M(CheckArea, 11054, "@_CHECK_AREA_: unbalanced '(' - closing ')' not found")                                                                               \
    M(CheckAreaArgs, 11055, "@_CHECK_AREA_ expects arguments: ( <area> [, <behavior>] [, <attr>...] )")                                                        \
    M(CheckAreaMissing, 11056, "@_CHECK_AREA_: missing required area argument")                                                                                \
    M(CheckAreaUnknown, 11057, "@_CHECK_AREA_: unknown area '{}'")                                                                                             \
    M(CheckAreaInvalid, 11058, "@_CHECK_AREA_: second argument must be one of 'default|ignore|warning|error', got '{}'")                                       \
    M(PragmaUnbalanced, 11059, "{}: unbalanced '(' - closing ')' not found")                                                                                   \
    M(PragmaArgs, 11060, "{} expects arguments: {}")                                                                                                           \
    M(DebugScope, 11061, "@_DEBUG_SCOPE_: name masks must precede named options (supported options: {})")                                                      \
    M(DebugScopeEmpty, 11062, "@_DEBUG_SCOPE_: empty name mask")                                                                                               \
    M(DebugScopeOption, 11063, "@_DEBUG_SCOPE_: {} (supported options: {})")                                                                                   \
    M(MatchOperator, 11064, "operator '{}' is not allowed in a match; use one of '==', '===', '~', '~~', '~~~', '<~', '<~~'")                                  \
    M(MacroRecursion, 11065, "recursive macro '{}' (expansion did not terminate; possible self-recursion)")                                                    \
    M(LexerError, 11066, "{}")                                                                                                                                 \
    M(BraceMismatch, 11067, "{}")                                                                                                                              \
    M(DebugArgs, 11068, "@_DEBUG_ expects arguments: {}")                                                                                                      \
    M(SyntaxReference, 11069, "a reference capture requires a variable name; write '[&name]' (or capture by value '[name]')")                                  \
    M(SyntaxBitwise, 11070, "bitwise operator '{}' is binary; only '.~.' (NOT) is a prefix operator")                                                          \
    M(SyntaxDirectly, 11071, "directly-invoked lambda is not supported; wrap the lambda and call it: ( lambda )(args)")                                        \
    M(SyntaxDo, 11072,                                                                                                                                         \
      "Do not use division by one (e.g. 123/1), as this operation does not make sense, but it is easy to confuse it with the notation of a rational literal "  \
      "(123\\1).")                                                                                                                                             \
    M(SyntaxImplicit, 11073, "implicit capture '[=]' is not supported; list the captured names explicitly: '[a, b]'")                                          \
    M(SyntaxOnly, 11074, "only a move-discard '(x :=: _)' is allowed in argument position; swap of two lvalues is a statement")                                \
    M(PragmaSwitchArgs, 11075, "@_OPTION_SWITCH_ expects <selector> followed by <label>, <branch> pairs (a '_' label branch is the default)!")                 \
    M(PragmaSwitchLabel, 11076, "@_OPTION_SWITCH_ duplicates label '{}'!")                                                                                     \
    M(PragmaSwitchNoMatch, 11077, "@_OPTION_SWITCH_: no branch matches selector '{}' and no '_' default branch is given!")                                     \
    M(TypedLiteralParen, 11078, "typed literal comparison needs parentheses: write (value:Type) < ... (a bare ':Type<' in value position opens a template)")   \
    M(OptionalInTypePosition, 11079,                                                                                                                           \
      "optional marker '?' is only allowed on a variable/field/parameter declaration (after the name); in a type position (return/alias/cast) use the "        \
      "explicit form 'Optional<T>'")                                                                                                                           \
    M(ArrayLiteralNeedsComma, 11080,                                                                                                                           \
      "array literal requires a trailing comma before ']': write '[,]' (empty) or '[x,]' — a bare '[]'/'[x]' is a lambda capture list, not an array literal")  \
    M(NaturalBitwiseForm, 11081, "natural bitwise operator '{}' is not available; use the dotted form '{}'")                                                   \
    M(TernaryConditionalUnsupported, 11082,                                                                                                                    \
      "conditional operator '?:' is not supported; use an 'if else' statement as expression or the 'iif(cond, a, b)' macro")                                   \
    M(NaturalBitwiseCompoundAssign, 11083,                                                                                                                     \
      "C++ compound bitwise assignment '{}' is not available; TrustLang has no compound bitwise operator (bitwise ops are dotted) — write 'a = a {} b'")       \
    M(NaturalBitwiseNot, 11084, "bitwise NOT is the prefix operator '.~.' (keyword 'bit_not'); the bare '~' is the nominal type-check operator ('x ~ :T')")    \
    M(StatementSemicolon, 11085, "a block/namespace statement must be terminated with ';'")                                                                    \
    M(AppendOperatorSpacing, 11086, "append operator '[]=' is a single token and must be written without spaces")                                              \
    M(NaturalBitwiseShift, 11087, "natural shift operator '{}' is not available; use {}")                                                                      \
    M(NaturalBitwiseShiftForm, 11088,                                                                                                                          \
      "unknown dotted shift operator '{}'; left shift is '.<.'; right shifts are '.>.' (logical) and '.>>.' (arithmetic/sign-propagating)")                    \
    M(NestedTypeNeedsColon, 11090, "nested type declaration in a class body requires a leading ':' — write ':Type ::= ...;'")                                  \
    M(UnsupportedForLoop, 11091, "'for' loops are not supported: write a 'while' loop with an explicit condition and index/step update")                       \
    M(SwitchBranchSyntax, 11092,                                                                                                                               \
      "switch branches use braced call syntax: 'case(value) {{ ... }};' and 'default {{ ... }};' (no fallthrough; 'match' is the preferred form)")             \
    M(MacroNameUsedAsIdentifier, 11093,                                                                                                                        \
      "macro '{}' cannot be used as an identifier here: its expansion produces unexpected syntax; rename it or use the dot-sigil form ('.{}') for a "          \
      "member/field")                                                                                                                                          \
    M(SemicolonAfterDsl, 11094,                                                                                                                                \
      "expected ';' after the previous statement; DSL constructs (if/else, while, match, try) are statements and must be terminated with ';'")                 \
    M(IncompleteMemberInitializer, 11095, "incomplete member: expected an initializer before ';' — a :Struct/:Class member is declared as `name: Type := _;`") \
    M(ModuleExtraPath, 11096, "unexpected module path: a module path uses a single '\\' separator between group and name — write `\\\\group\\name()`")         \
    M(LineContinuationSpacing, 11097,                                                                                                                          \
      "Line continuation must be immediately followed by newline; whitespace between the backslash and the newline is not allowed")                            \
    M(DslKeywordUsedAsIdentifier, 11098, "'{}' is a reserved DSL keyword and cannot be used as an identifier here; rename it{}")                               \
    M(CppLineComment, 11099, "'//' is the integer-division operator in TrustLang, not a comment; use '#' for a line comment or '/* ... */' for a block comment")

TRUST_ERROR_SET(trust::syntax, ErrorId, SYNTAX_ERROR_LIST)

#undef SYNTAX_ERROR_LIST
