#pragma once

// Диагностики и feature-флаги компонента semantic (единый источник данных для них).
// TRUST_DIAG_SET/TRUST_FLAG_SET генерируют trust::semantic::DiagId/FlagKind + ADL-доступы.

#include "diag/diag_set.hpp"
#include "diag/flag_ids.hpp"

#define SEMANTIC_DIAG_LIST(M)                                                                                                                                  \
    M(UnusedVariable, "unused-variable", Warning, "Unused variable", WG_Wall | WG_Wextra | WG_Wunused)                                                         \
    M(RefKindDup, "ref-kind-dup", Warning,                                                                                                                     \
      "Reference kind is specified both before the variable and its type (the variable-side qualifier is redundant; silence with -Wref-kind-dup=ignore)",      \
      WG_Wextra)                                                                                                                                               \
    M(UnusedParameter, "unused-parameter", Warning, "Unused function parameter", WG_Wall | WG_Wextra | WG_Wunused)                                             \
    M(Embed, "embed", Warning, "#embed / embed directive", WG_Wall | WG_Wpedantic)                                                                             \
    M(NoSigil, "sigil", Warning, "Missing sigil (@, $, ...)", WG_Wpedantic)                                                                                    \
    M(Format, "format", Error, "Format string / argument mismatch", WG_Wall | WG_Wformat)                                                                      \
    M(StackCheckInfer, "stack-check-infer", Warning, "Recursive function not protected by stack guard (with --stack-check=recursion|auto)", WG_None)           \
    M(WidenAny, "widen-any", Warning, "Implicit widening numeric conversion", WG_Wextra | WG_Wconversion)                                                      \
    M(WidenVariant, "widen-variant", Error,                                                                                                                    \
      "Incompatible value types in one variable/field: a group change is not an allowed automatic widening (Error by default; allow with "                     \
      "-Wwiden-variant=warning)",                                                                                                                              \
      WG_Wextra | WG_Wconversion)                                                                                                                              \
    M(DynamicTypeCheck, "dynamic-type-check", Warning,                                                                                                         \
      "Type-check operator is evaluated at runtime (dynamic type information is used; silence with -Wdynamic-type-check=ignore)", WG_None)                     \
    M(Solver, "solver", Warning, "Trust condition(s) present (severity of the presence diagnostic; silence with -Wsolver=ignore)", WG_None)                    \
    M(BuiltinOverride, "builtin-override", Warning,                                                                                                            \
      "Explicit implementation of a built-in type replaces the default standard library implementation (severity; silence with -Wbuiltin-override=ignore)",    \
      WG_None)                                                                                                                                                 \
    M(Shadow, "shadow", Warning, "Declaration shadows an outer name (variable/parameter)", WG_Wextra)                                                          \
    M(ReservedIdentifier, "reserved-identifier", Warning,                                                                                                      \
      "Identifier encodes to a name reserved by C++ ('__' anywhere or '_' followed by an uppercase letter)", WG_None)                                                          \
    M(WithRefWithoutCapture, "with-ref-without-capture", Warning, "with binding copies a reference without '*'; use '*ref' to lock access", WG_Wextra)         \
    M(DoubleCapture, "double-capture", Warning,                                                                                                                \
      "The same reference is captured ('*ref') more than once in one expression (self-deadlock risk for synchronized references)", WG_Wextra)                  \
    M(ClassMemberDot, "class-member-dot", Warning, "Class field/method should be registered with a leading '.'", WG_Wextra)                                    \
    M(FieldSelectorWithoutObject, "field-selector-without-object", Error,                                                                                      \
      "Field selector '.name' requires an object ('obj.name'); implicit-this access is not supported", WG_None)                                                \
    M(StaticMemberAsField, "static-member-as-field", Warning, "Accessing a static member of a class as an instance field", WG_Wextra)                          \
    M(Dependent, "dependent", Warning, "Mutation/move of a source while a dependent view is alive (severity; silence with -Wdependent=ignore)", WG_Wextra)     \
    M(NativeRef, "native-ref", Warning, "Use of a native (raw) C++ reference (transitional compat axis; silence with -Wnative-ref=ignore)", WG_Wextra)         \
    M(DependentRegionMismatch, "dependent-region-mismatch", Warning,                                                                                           \
      "Derived view outlives its source (region mismatch); keep the view within the source's lifetime", WG_None)                                               \
    M(DependentOwnerMoved, "dependent-owner-moved", Warning, "Source is moved/reset while a derived view is alive", WG_None)                                   \
    M(DependentOwnerMutated, "dependent-owner-mutated", Warning, "Source is mutated while a derived view is alive", WG_None)                                   \
    M(DependentEscape, "dependent-escape", Warning, "Derived @[dependent] view escapes its scope (returned/stored out)", WG_None)                              \
    M(UnhandledAttr, "unhandled-attr", Warning,                                                                                                                \
      "Attribute is not handled by the analyzer or the C++ code generator (severity; silence with -Wunhandled-attr=ignore)", WG_None)                          \
    M(FuncAttrMismatch, "func-attr-mismatch", Error,                                                                                                           \
      "Manually set '@[func_const]'/'@[func_pure]' contradicts the analyzed function body (its effects read/write global state or write through "              \
      "reference arguments); remove the attribute or fix the body (severity; silence with -Wfunc-attr-mismatch=ignore)",                                       \
      WG_None)                                                                                                                                                 \
    M(CheckArea, "check-area", Warning, "Macro used in a forbidden syntactic area (violates @_CHECK_AREA_; severity; silence with -Wcheck-area=ignore)",     \
      WG_None)                                                                                                                                                 \
    M(RecursiveShared, "recursive-shared", Error,                                                                                                              \
      "Recursive strong (shared) reference cycle in class fields (owning loops leak); break it with 'weak' (severity; silence with "                           \
      "-Wrecursive-shared=ignore)",                                                                                                                            \
      WG_None)                                                                                                                                                 \
    M(RecursiveUnique, "recursive-unique", Error,                                                                                                              \
      "Mutually exclusive ('unique') ownership cycle in class fields (exclusive ownership cannot be mutual; silence with -Wrecursive-unique=ignore)", WG_None) \
    M(RecursiveValue, "recursive-value", Error,                                                                                                                \
      "Recursive value containment in class fields (the type would have infinite size; silence with -Wrecursive-value=ignore)", WG_None)                       \
    M(UnmatchedMask, "unmatched-mask", Warning, "Import mask matches no exported declaration of the module (severity; silence with -Wunmatched-mask=ignore)",  \
      WG_None)                                                                                                                                                 \
    M(EmptyImport, "empty-import", Warning,                                                                                                                    \
      "Import brings no declarations into scope (the module exports nothing); indicates a wrong module path or an empty group", WG_None)                       \
    M(DuplicateImport, "duplicate-import", Error,                                                                                                              \
      "Duplicate import of the same file with the same normalized masks in one scope (severity; silence with -Wduplicate-import=ignore)", WG_None)             \
    M(ReflectUnknown, "reflect-unknown", Error,                                                                                                                \
      "Unknown compiler builtin '_name_' (the _..._ name space is reserved; the registry of builtins is closed)", WG_None)                                 \
    M(ReflectArg, "reflect-arg", Error,                                                                                                                        \
      "Compiler builtin argument does not match its registry contract (arity, type argument ':T' vs value, declaration form)", WG_None)                        \
    M(ReflectUnsupported, "reflect-unsupported", Error,                                                                                                        \
      "Compiler builtin is applied to an entity that has no such reflection fact (non-record, forward declaration, non-enum, overload set)", WG_None)          \
    M(ThreadExternalAccess, "thread-external-access", Error,                                                                                                   \
      "Thread body accesses an external variable without a thread-safe marker ('@[thread_safe]'), a synchronizing access policy, or '@[readonly]' (severity; " \
      "silence with -Wthread-external-access=ignore)",                                                                                                         \
      WG_None)                                                                                                                                                 \
    M(ThreadUnsafeCall, "thread-unsafe-call", Error,                                                                                                           \
      "Thread-safe function calls a function/method that has no proven '@[thread]' contract: its effect on shared state is not proven thread-safe "            \
      "(severity; silence with -Wthread-unsafe-call=ignore)",                                                                                                  \
      WG_None)                                                                                                                                                 \
    M(ThreadUnsafeLaunch, "thread-unsafe-launch", Error,                                                                                                       \
      "Launch target is not proven thread-safe (no '@[thread]' contract); execution in a separate thread is unsafe (severity; silence with "                   \
      "-Wthread-unsafe-launch=ignore)",                                                                                                                        \
      WG_None)                                                                                                                                                 \
    M(FuncAttrUnverified, "func-attr-unverified", Warning,                                                                                                     \
      "A manually set '@[func_const]'/'@[func_pure]' could not be verified: the body calls opaque code (native/import) with no analyzable contract "           \
      "(severity; silence with -Wfunc-attr-unverified=ignore)",                                                                                                \
      WG_None)                                                                                                                                                 \
    M(InboundsAttr, "inbounds-attr", Error,                                                                                                                    \
      "'@[inbounds]' applies only to the index operator '[]' (unchecked-access opt-out); it is meaningless on other operators or on a range slice (silence "   \
      "with -Winbounds-attr=ignore)",                                                                                                                          \
      WG_None)                                                                                                                                                 \
    M(EmptyRange, "empty-range", Error,                                                                                                                        \
      "Statically empty range: with the default ascending step start must be < stop; for a descending range write an explicit negative step (e.g. 'a..b..-1') "  \
      "(severity; silence with -Wempty-range=ignore)",                                                                                                         \
      WG_None)

TRUST_DIAG_SET(trust::semantic, DiagId, SEMANTIC_DIAG_LIST)

// SEMANTIC_DIAG_LIST намеренно НЕ #undef'ится: пер-компонентный регистратор диагностик
// (name_resolution.cpp) переиспользует его для авто-регистрации всех severity-опций.
// Каждый член списка → `opts.add(trust::semantic::DiagId::X);` (без ручного списка opts.add(...)).
#define SEMANTIC_DG_ADD_OPT(NAME, cli, sev, help, grp) opts.add(trust::semantic::DiagId::NAME);

// Формат строки SEMANTIC_FLAG_LIST: M(EnumName, "cli", "default_value", DiagGroup, "help").
// Значение по умолчанию value-флага идёт СРАЗУ ПОСЛЕ имени опции, описание - последним аргументом
// ("" = нет значения по умолчанию); валидаторы значений - функции, регистрируются отдельно
// в регистраторе (setFlagValidator).
#define SEMANTIC_FLAG_LIST(M)                                                                                                                               \
    M(Lint, "lint", "", DiagGroup::Analysis, "Lint analyzer (unused variables/parameters); =aggressive for errors")                                         \
    M(Effect, "effect", "", DiagGroup::Analysis, "Effect/effects analyzer")                                                                                 \
    M(Trust, "trust", "", DiagGroup::Analysis, "Trust checker (memory safety)")                                                                             \
    M(Extended, "extended", "", DiagGroup::Analysis, "Extended analysis")                                                                                   \
    M(SolverLoop, "solver-loop", "warning", DiagGroup::Analysis, "Loop verification when no invariant/unroll: ignore|warning|error (default: warning)")     \
    M(SolverLoopUnroll, diag::flag_id::kSolverLoopUnroll, "", DiagGroup::Analysis, "Unroll loops without an invariant (behavioral; default: off)")          \
    M(RuntimeTypeInfo, diag::flag_id::kRuntimeTypeInfo, "on", DiagGroup::Analysis,                                                                          \
      "Use runtime type information for dynamic type checks (on|off); disabling it turns dynamic '~' into a compile-time error")                            \
    M(MethodTables, diag::flag_id::kMethodTables, "on", DiagGroup::Analysis,                                                                                \
      "Emit runtime method tables for dynamic interface checks (on|off); disabling it turns dynamic '<~'/'<~~' into a compile-time error")                  \
    M(Reflection, diag::flag_id::kReflection, "off", DiagGroup::Analysis,                                                                                   \
      "Opt-in runtime type-name index for string type names (on|off); off makes a string type variable a compile-time error")                               \
    M(SolverMode, diag::flag_id::kSolverMode, "", DiagGroup::Analysis, "Solver behavior: assert|export|calculate (runtime checks / SMT export + run)")      \
    M(Keywords, diag::flag_id::kKeywords, "", DiagGroup::Analysis,                                                                                          \
      "Macro names that may be written without the '@' sigil (keyword-like); comma-separated, entries may keep a leading '@'")                              \
    M(StackCheck, diag::flag_id::kStackCheck, "explicit", DiagGroup::Analysis,                                                                              \
      "Stack overflow protection mode: off|explicit|recursion|auto (default: explicit)")                                                                    \
    M(StackCheckReserve, diag::flag_id::kStackCheckReserve, "", DiagGroup::Analysis,                                                                        \
      "Minimum stack reserve (bytes) for exception handling, added to all stack checks; empty = runtime default (8192)")                                    \
    M(StackCheckFunctions, diag::flag_id::kStackCheckFunctions, "", DiagGroup::Analysis,                                                                    \
      "Comma-separated function names limiting the automatic stack limit (m_stack_limit from .stack_sizes); empty = all functions; a name not declared in " \
      "this unit is emitted verbatim as an external linker symbol (-Wstack-check-fn-symbol)")

TRUST_FLAG_SET(trust::semantic, FlagKind, SEMANTIC_FLAG_LIST)

// SEMANTIC_FLAG_LIST намеренно НЕ #undef'ится: регистратор диагностик переиспользует его для
// авто-регистрации ВСЕХ флагов. Каждый член списка → `opts.addFlag(FlagKind::X, defval)`; значение
// по умолчанию задаётся внутри addFlag (валидированная регистрация); валидаторы - функции, ручные.
#define SEMANTIC_FL_ADD_OPT(NAME, cli, defval, grp, help) opts.addFlag(trust::semantic::FlagKind::NAME, defval);
