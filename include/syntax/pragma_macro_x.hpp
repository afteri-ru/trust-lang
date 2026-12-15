#pragma once

// ЕДИНСТВЕННЫЙ источник прагм (препроцессорных макросов) @_PRAGMA_*/@_OPTION_*/@_HYGIENIC_.
// X-macro: X(Name, "name", ("description")). Описание - та же справка, что сидируется в
// Context::macroDocs (доки прагм задаются ЗДЕСЬ, а не в ветках кода, чтобы не рассинхронизироваться).

#define TRUST_PRAGMA_MACROS(X)                                                                                                                             \
    X(Hygienic, "@_HYGIENIC_", ("Generate a hygienic (fresh, unique per file) identifier: @_HYGIENIC_(<ident>)."))                                         \
    X(Option, "@_OPTION_",                                                                                                                                 \
      ("Set or override a compiler option from this point in the current source file (positional, Clang/GCC-like; bound the scope with "                   \
       "@_OPTION_PUSH_/@_OPTION_POP_). Feature flag: @_OPTION_(\"<flag>\", \"on|off|1|0|true|false|ignore\") or a flag value. Diagnostic option: "         \
       "@_OPTION_(\"<name>\", \"error|warning|note|ignore\"); affects late checks by diagnostic location."))                                               \
    X(OptionPush, "@_OPTION_PUSH_",                                                                                                                        \
      ("Push the current compiler options (severity overrides and feature flags) onto a stack (restore later with @_OPTION_POP_)."))                       \
    X(OptionPop, "@_OPTION_POP_", ("Pop the compiler options stack, restoring the previous options at this source position."))                             \
    X(OptionTrue, "@_OPTION_TRUE_",                                                                                                                        \
      ("Conditionally expand <lex>... if the feature flag <flag> is enabled: @_OPTION_TRUE_(<flag>, <lex>...). Expands to nothing when the flag is "       \
       "disabled."))                                                                                                                                       \
    X(OptionFalse, "@_OPTION_FALSE_",                                                                                                                      \
      ("Conditionally expand <lex>... if the feature flag <flag> is disabled: @_OPTION_FALSE_(<flag>, <lex>...). Expands to nothing when the flag is "     \
       "enabled."))                                                                                                                                        \
    X(OptionIIf, "@_OPTION_IIF_",                                                                                                                          \
      ("Choose one of two branches by the feature flag: @_OPTION_IIF_(<flag>, <true>, <false>). Expands to <true> when the flag is enabled, otherwise to " \
       "<false>."))                                                                                                                                        \
    X(OptionSwitch, "@_OPTION_SWITCH_",                                                                                                                    \
      ("Select one of N branches by a value: @_OPTION_SWITCH_(<selector>, <label>, <branch>, ...). A '_' label names the default branch; when no label "   \
       "matches and no '_' branch is given it is a compile error. Branches may be raw token sequences ``...``."))                                          \
    X(PragmaMessage, "@_PRAGMA_MESSAGE_", ("Emit an informational note to the diagnostic output: @_PRAGMA_MESSAGE_(\"text\", ...)."))                      \
    X(PragmaWarning, "@_PRAGMA_WARNING_", ("Emit a warning to the diagnostic output: @_PRAGMA_WARNING_(\"text\", ...)."))                                  \
    X(PragmaError, "@_PRAGMA_ERROR_", ("Emit an error to the diagnostic output: @_PRAGMA_ERROR_(\"text\", ...)."))                                         \
    X(PragmaExpected, "@_PRAGMA_EXPECTED_", ("Assert the next token is one of the given string representations: @_PRAGMA_EXPECTED_(\"tok\", ...)."))       \
    X(TryClose, "@_PRAGMA_TRY_CLOSE_",                                                                                                                     \
      ("Make the final closing brace of the current try block become the try-closer (\"|}\"): "                                                            \
       "@_PRAGMA_TRY_CLOSE_(\"*}\"). Used by the try-family DSL macros to provide classic try { ... } syntax."))                                           \
    X(PragmaDoc, "@_PRAGMA_DOC_",                                                                                                                          \
      ("Set or override the documentation of an existing macro: @_PRAGMA_DOC_(\"<name>\", \"<text>\"). Only overrides an already documented macro."))
