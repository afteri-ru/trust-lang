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
    M(Format, "format", Error, "Format string / argument mismatch", WG_Wall | WG_Wformat)                                                                      \
    M(FormatExtraArgs, "format-extra-args", Warning, "Format string has unused arguments (the format string may be incomplete)", WG_Wall | WG_Wformat)         \
    M(StackCheckInfer, "stack-check-infer", Warning, "Recursive function not protected by stack guard (with --stack-check=recursion|auto)", WG_None)           \
    M(WidenAny, "widen-any", Warning, "Implicit widening numeric conversion", WG_Wextra | WG_Wconversion)                                                      \
    M(WidenVariant, "widen-variant", Error,                                                                                                                    \
      "Incompatible value types in one variable/field: a group change is not an allowed automatic widening (Error by default; allow with "                     \
      "-Wwiden-variant=warning)",                                                                                                                              \
      WG_Wextra | WG_Wconversion)                                                                                                                              \
    M(DynamicTypeCheck, "dynamic-type-check", Warning,                                                                                                         \
      "Type-check operator is evaluated at runtime (dynamic type information is used; silence with -Wdynamic-type-check=ignore)", WG_None)                     \
    M(UnprovenDowncast, "unproven-downcast", Warning,                                                                                                          \
      "The parent hierarchy of a dynamic cast '~>' cannot be proven at compile time, so a runtime check (C++ dynamic_cast/RTTI) is generated; declare the "    \
      "parent hierarchy (for a native '::-' import, add its base classes to the import); silence with -Wunproven-downcast=ignore",                             \
      WG_None)                                                                                                                                                 \
    M(Slicing, "slicing", Warning,                                                                                                                             \
      "Copying a polymorphic value into a by-value base slices its dynamic type (the copy becomes the base); use a reference/pointer or the exact \
dynamic cast '~~>' (silence with -Wslicing=ignore)",                                                                                                           \
      WG_None)                                                                                                                                                 \
    M(SharedValueCast, "shared-value-cast", Warning,                                                                                                           \
      "Cast '{}' applied to `*` of a smart reference produces a VALUE copy of the pointee: mutations and the dynamic type are lost (upcast of a copy "         \
      "slices); cast the handle itself instead (e.g. 's ~> :T') (silence with -Wshared-value-cast=ignore)",                                                    \
      WG_None)                                                                                                                                                 \
    M(GlobalNameCollision, "global-name-collision", Error,                                                                                                     \
      "Top-level function '{}' has the same name as imported native C/C++ symbol '{}'; the generated global C++ definition may shadow the C symbol "           \
      "(e.g. std::round calling ::round); wrap it in an explicit namespace ('Ns:: {{ ... }}')",                                                                \
      WG_None)                                                                                                                                                 \
    M(Solver, "solver", Warning, "Trust condition(s) present (severity of the presence diagnostic; silence with -Wsolver=ignore)", WG_None)                    \
    M(BuiltinOverride, "builtin-override", Warning,                                                                                                            \
      "Explicit implementation of a built-in type replaces the default standard library implementation (severity; silence with -Wbuiltin-override=ignore)",    \
      WG_None)                                                                                                                                                 \
    M(Shadow, "shadow", Warning, "Declaration shadows an outer name (variable/parameter)", WG_Wextra)                                                          \
    M(ReservedIdentifier, "reserved-identifier", Warning,                                                                                                      \
      "Identifier encodes to a name reserved by C++ ('__' anywhere or '_' followed by an uppercase letter)", WG_None)                                          \
    M(WithWithoutCapture, "with-without-capture", Warning,                                                                                                     \
      "with binding copies a reference without capture; reference capture is not performed (capture with '*ref', or use the reference directly)", WG_Wextra)   \
    M(DoubleCapture, "double-capture", Warning,                                                                                                                \
      "The same reference is captured ('*ref') more than once in one expression (self-deadlock risk for synchronized references)", WG_Wextra)                  \
    M(ClassMemberDot, "class-member-dot", Warning, "Class field/method should be registered with a leading '.'", WG_Wextra)                                    \
    M(FieldSelectorWithoutObject, "field-selector-without-object", Error,                                                                                      \
      "Field selector '.name' requires an object ('obj.name'); implicit-this access is only available inside an instance method", WG_None)                     \
    M(StaticMemberAsField, "static-member-as-field", Warning, "Accessing a static member of a class as an instance field", WG_Wextra)                          \
    M(BaseFieldInit, "base-field-init", Warning,                                                                                                               \
      "base-qualified assignment '{}' assigns a field of the already-constructed base subobject, not initializes the base; use 'self.<field>' and give the "   \
      "base "                                                                                                                                                  \
      "a default constructor or default field values",                                                                                                         \
      WG_None)                                                                                                                                                 \
    M(Dependent, "dependent", Error, "Mutation/move of a source while a dependent view is alive (severity; silence with -Wdependent=ignore)", WG_Wextra)       \
    M(NativeRef, "native-ref", Warning, "Use of a native (raw) C++ reference (transitional compat axis; silence with -Wnative-ref=ignore)", WG_Wextra)         \
    M(NativeImportAlias, "native-import-alias", Warning,                                                                                                       \
      "Native class imported with '::=' creates a new nominal class; use '::-' to import the native class preserving its C++ ABI", WG_None)                    \
    M(DependentRegionMismatch, "dependent-region-mismatch", Warning,                                                                                           \
      "Derived view outlives its source (region mismatch); keep the view within the source's lifetime", WG_None)                                               \
    M(DependentOwnerMoved, "dependent-owner-moved", Warning, "Source is moved/reset while a derived view is alive", WG_None)                                   \
    M(DependentOwnerMutated, "dependent-owner-mutated", Warning, "Source is mutated while a derived view is alive", WG_None)                                   \
    M(DependentEscape, "dependent-escape", Error, "Derived @[dependent@] view escapes its scope (returned/stored out)", WG_None)                               \
    M(UnhandledAttr, "unhandled-attr", Warning,                                                                                                                \
      "Attribute is not handled by the analyzer or the C++ code generator (severity; silence with -Wunhandled-attr=ignore)", WG_None)                          \
    M(ThrowNotException, "throw-not-exception", Error,                                                                                                         \
      "Thrown value type is not an exception (a subtype of ':Error'/':std::exception'); the operator '%| x |%' does not wrap values automatically — "          \
      "make the thrown type inherit ':Error'/':std::exception' (severity; silence with -Wthrow-not-exception=ignore)",                                         \
      WG_None)                                                                                                                                                 \
    M(EmptyThrow, "empty-throw", Error,                                                                                                                        \
      "Empty unnamed transfer carries no value; use '%|%' to rethrow the caught exception or provide an exception value (silence with -Wempty-throw=ignore)",  \
      WG_None)                                                                                                                                                 \
    M(UncheckedPtrIndex, "unchecked-ptr-index", Warning,                                                                                                       \
      "Indexing a raw pointer ('ptr<...>') is not bounds-checked; use a span (StrSpan/ByteSpan::sub) or mark the access '@[inbounds@]' (silence with "         \
      "-Wunchecked-ptr-index=ignore)",                                                                                                                         \
      WG_None)                                                                                                                                                 \
    M(FloatIndex, "float-index", Warning, "Container index is a floating-point value; indices must be integers (silence with -Wfloat-index=ignore)", WG_None)  \
    M(FuncAttrMismatch, "func-attr-mismatch", Error,                                                                                                           \
      "Manually set '@[func_const@]'/'@[func_pure@]' contradicts the analyzed function body (its effects read/write global state or write through "            \
      "reference arguments); remove the attribute or fix the body (severity; silence with -Wfunc-attr-mismatch=ignore)",                                       \
      WG_None)                                                                                                                                                 \
    M(CheckArea, "check-area", Warning, "Macro used in a forbidden syntactic area (violates @_CHECK_AREA_; severity; silence with -Wcheck-area=ignore)",       \
      WG_None)                                                                                                                                                 \
    M(RecursiveShared, "recursive-shared", Error,                                                                                                              \
      "Recursive strong (shared) reference cycle in class fields (owning loops leak); break it with 'weak' (severity; silence with "                           \
      "-Wrecursive-shared=ignore, or locally at module/block level via @_OPTION_PUSH_/@_OPTION_(\"recursive-shared\",\"ignore\")/@_OPTION_POP_ "               \
      "— not inside the class member list)",                                                                                                                   \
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
    M(ReflectUnknown, "reflect-unknown", Error, "Unknown compiler builtin '_name_' (the _..._ name space is reserved; the registry of builtins is closed)",    \
      WG_None)                                                                                                                                                 \
    M(ReflectArg, "reflect-arg", Error,                                                                                                                        \
      "Compiler builtin argument does not match its registry contract (arity, type argument ':T' vs value, declaration form)", WG_None)                        \
    M(ReflectUnsupported, "reflect-unsupported", Error,                                                                                                        \
      "Compiler builtin is applied to an entity that has no such reflection fact (non-record, forward declaration, non-enum, overload set)", WG_None)          \
    M(ThreadExternalAccess, "thread-external-access", Error,                                                                                                   \
      "Thread body accesses an external variable without a thread-safe marker ('@[thread_safe@]'), a synchronizing access policy, or '@[const@]' (severity; "  \
      "silence with -Wthread-external-access=ignore)",                                                                                                         \
      WG_None)                                                                                                                                                 \
    M(ThreadUnsafeCall, "thread-unsafe-call", Error,                                                                                                           \
      "Thread-safe function calls a function/method that has no proven '@[thread@]' contract: its effect on shared state is not proven thread-safe "           \
      "(severity; silence with -Wthread-unsafe-call=ignore)",                                                                                                  \
      WG_None)                                                                                                                                                 \
    M(ThreadUnsafeLaunch, "thread-unsafe-launch", Error,                                                                                                       \
      "Launch target is not proven thread-safe (no '@[thread@]' contract); execution in a separate thread is unsafe (severity; silence with "                  \
      "-Wthread-unsafe-launch=ignore)",                                                                                                                        \
      WG_None)                                                                                                                                                 \
    M(FuncAttrUnverified, "func-attr-unverified", Warning,                                                                                                     \
      "A manually set '@[func_const@]'/'@[func_pure@]' could not be verified: the body calls opaque code (native/import) with no analyzable contract "         \
      "(severity; silence with -Wfunc-attr-unverified=ignore)",                                                                                                \
      WG_None)                                                                                                                                                 \
    M(InboundsAttr, "inbounds-attr", Error,                                                                                                                    \
      "'@[inbounds@]' applies only to the index operator '[]' (unchecked-access opt-out); it is meaningless on other operators or on a range slice (silence "  \
      "with -Winbounds-attr=ignore)",                                                                                                                          \
      WG_None)                                                                                                                                                 \
    M(EmptyRange, "empty-range", Error,                                                                                                                        \
      "Statically empty range: with the default ascending step start must be < stop; for a descending range write an explicit negative step (e.g. "            \
      "'a..b..-1') "                                                                                                                                           \
      "(severity; silence with -Wempty-range=ignore)",                                                                                                         \
      WG_None)                                                                                                                                                 \
    M(EnumMatchNot, "enum-match-not-exhaustive", Error,                                                                                                        \
      "match on enum is not exhaustive: some members are not covered and there is no default branch (severity; silence with "                                  \
      "-Wenum-match-not-exhaustive=ignore)",                                                                                                                   \
      WG_None)                                                                                                                                                 \
    M(TypeMatchNot, "type-match-not-exhaustive", Error,                                                                                                        \
      "match on types is not exhaustive: some dynamic types are not covered and there is no default/branch catch-all (severity; silence with "                 \
      "-Wtype-match-not-exhaustive=ignore)",                                                                                                                   \
      WG_None)                                                                                                                                                 \
    M(NamingClass, "naming-class", Warning, "Type/class name should be PascalCase (identifier-naming recommendation; enable with -Wnaming)", WG_None)          \
    M(NamingTemplate, "naming-template", Warning,                                                                                                              \
      "Template-definition name should have a 'T' prefix (identifier-naming recommendation; enable with -Wnaming)", WG_None)                                   \
    M(NamingFunction, "naming-function", Warning, "Function/method name should be camelCase (identifier-naming recommendation; enable with -Wnaming)",         \
      WG_None)                                                                                                                                                 \
    M(NamingLocal, "naming-local", Warning, "Local variable name should be snake_case (identifier-naming recommendation; enable with -Wnaming)", WG_None)      \
    M(MemberSuperseded, "member-superseded", Warning,                                                                                                          \
      "member '{}' of type '{}' is superseded by the type-scope extension '{}'; the extension replaces the member implementation (raise to "                   \
      "error with -Wmember-superseded=error)",                                                                                                                 \
      WG_None)                                                                                                                                                 \
    M(EnumExportIntegral, "enum-export-integral", Error,                                                                                                       \
      "exported enum '{}' requires an integer value type, but '{}' was resolved (severity; silence with -Wenum-export-integral=ignore)", WG_None)              \
    M(EnumExportTag, "enum-export-tag", Error,                                                                                                                 \
      "exported enum '{}' requires a plain C tag argument: @[export(\"TAG\")@] (severity; silence with -Wenum-export-tag=ignore)", WG_None)                    \
    M(EnumExportTagIs, "enum-export-tag-is", Error,                                                                                                            \
      "exported enum '{}' tag '{}' must be a plain C identifier without '::' (severity; silence with -Wenum-export-tag-is=ignore)", WG_None)                   \
    M(EnumMemberAttr, "enum-member-attr", Error,                                                                                                               \
      "attribute '@[{}@]' is not applicable to a C-enum enumerator of '{}' (variable-only attribute; silence with -Wenum-member-attr=ignore)", WG_None)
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
    M(Naming, "naming", "", DiagGroup::Analysis,                                                                                                            \
      "Identifier-naming analyzer (recommendations: class/namespace/template/function/local); off by default, -Wnaming enables it")                         \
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

// Error-коды компоненты semantic (единый формат: стабильный id, severity Error, не -W).
#define SEMANTIC_ERROR_LIST(M)                                                                                                                                 \
    M(Semantic0Current, 12000, "'$0' (current object) is only valid inside a method")                                                                          \
    M(Semantic0Runtime, 12001, "':$0' (runtime type of the current object) is only valid inside a method")                                                     \
    M(SemanticClosure, 12002, "a closure type cannot be converted to ':Any' (no C++ type name)")                                                               \
    M(SemanticClosureType, 12003, "a closure type cannot be converted to functional type '{}': a generic lambda has a templated call operator")                \
    M(SemanticFree, 12004, "a free operator must be declared at module scope")                                                                                 \
    M(SemanticGeneric, 12005, "a generic lambda with captures is not supported")                                                                               \
    M(SemanticRational, 12006, "a rational literal 'num\\den' must be typed 'Rational' (found '{}')")                                                          \
    M(SemanticSlice, 12007, "a slice step is not supported for Array/Str views; use a contiguous `a[i..j]`")                                                   \
    M(SemanticStructural, 12008, "a structural bound pattern must declare at least one field")                                                                 \
    M(SemanticStructuralBranch, 12009, "a structural branch '<~' is not allowed in this position (it expresses a bound/interface, not a value type)")          \
    M(SemanticType, 12010, "a type parameter pack cannot be used as an array element type")                                                                    \
    M(SemanticTypeParameter, 12011, "a type parameter pack in a lambda parameter is not supported")                                                            \
    M(SemanticTypeParameterPack, 12012, "a type parameter pack is not supported in an operator declaration")                                                   \
    M(SemanticTypeSet, 12013, "a type set in a lambda parameter is not supported")                                                                             \
    M(SemanticTypeSetIn, 12014, "a type set in a lambda return type is not supported")                                                                         \
    M(SemanticAlias, 12015, "alias name '{}' is already declared in this scope")                                                                               \
    M(SemanticAmbiguous, 12016, "ambiguous {} '{}': exported by {}; put declarations into distinct namespaces ('ns:: {{ ... }}') or use unique names")         \
    M(SemanticAmbiguousName, 12017, "ambiguous name '{}': found in several 'using' namespaces of one scope; qualify it explicitly")                            \
    M(SemanticAppend, 12018,                                                                                                                                   \
      "append '[]=' to a string container requires a value of the same string family; convert explicitly with toNarrow/toWide/toUtf8/toUtf16/toUtf32")         \
    M(SemanticArgument, 12019, "argument bound to a '@[thread@]' parameter must be a reference to a function ('& name') or a lambda")                          \
    M(SemanticArgumentDoes, 12020, "argument does not satisfy a template parameter bound of operator '{}'")                                                    \
    M(SemanticArgumentDoesNot, 12021, "argument does not satisfy the bound of operator '{}': {}")                                                              \
    M(SemanticAttribute, 12023, "attribute '@[{}@]' alignment {} exceeds the target maximum {} bytes")                                                         \
    M(SemanticAttributeApplies, 12024, "attribute '@[{}@]' applies only to a named function or method, not to a lambda, variable, parameter or type")          \
    M(SemanticAttributeAppliesOnly, 12025, "attribute '@[{}@]' applies only to functions/parameters, not to a variable/field")                                 \
    M(SemanticAttributeArgument, 12026, "attribute '@[{}@]' argument must be one of 'default', 'hidden', 'protected', 'internal' (got '{}')")                  \
    M(SemanticAttributeDoes, 12027, "attribute '@[{}@]' does not apply to {}")                                                                                 \
    M(SemanticAttributeDoesNot, 12028, "attribute '@[{}@]' does not apply to a type declaration")                                                              \
    M(SemanticAttributeIs, 12029, "attribute '@[{}@]' is not allowed on a Struct member: a POD type cannot be polymorphic")                                    \
    M(SemanticAttributeIsNot, 12030, "attribute '{}' is not supported on a function return type (qualifiers apply to variable/parameter declarations only)")   \
    M(SemanticAttributeIsNotSupported, 12031, "attribute '@[{}@]' is not supported on an operator method")                                                     \
    M(SemanticAttributeNodiscard, 12032, "attribute '@[nodiscard@]' cannot be applied to a destructor")                                                        \
    M(SemanticAttributeNodiscardRequires, 12033, "attribute '@[nodiscard@]' requires a non-void return type")                                                  \
    M(SemanticAttributeOptional, 12034, "attribute 'optional' is only applicable to a variable, field or function parameter declaration")                      \
    M(SemanticAttributeConst, 12035, "attribute '@[const@]' does not apply to a constructor or destructor (no 'const' qualifier)")                             \
    M(SemanticAttributeRequires, 12036, "attribute '@[{}@]' requires a {}")                                                                                    \
    M(SemanticAttributeRequiresPositive, 12037, "attribute '@[{}@]' requires a positive power-of-two byte count (got '{}')")                                   \
    M(SemanticAttributeThread, 12038, "attribute '@[thread_safe@]' applies to a type definition, not to a function declaration")                               \
    M(SemanticAttributes, 12039, "attributes '@[{}@]' and '@[{}@]' are mutually exclusive on the same declaration")                                            \
    M(SemanticAwaitable, 12040, "@[awaitable@] applies to a type declaration, not to a function")                                                              \
    M(SemanticBase, 12041, "base type '{}' must be a Struct/Class or a native class")                                                                          \
    M(SemanticBaseType, 12042, "base type '{}' of native class '{}' must be a Struct/Class")                                                                   \
    M(SemanticBitwise, 12043, "bitwise '.~.' requires an integer operand")                                                                                     \
    M(SemanticBoolean, 12044, "boolean conversion 'Bool' must declare the return type ':Bool'")                                                                \
    M(SemanticBooleanConversion, 12045, "boolean conversion 'Bool' takes no parameters, got {}")                                                               \
    M(SemanticBooleanLiteral, 12046, "boolean literal must be 0 or 1 (found '{}')")                                                                            \
    M(SemanticValueTemplateParamOn, 12530, "value template parameters are not supported on a built-in type implementation")                                    \
    M(SemanticBuilt, 12048, "built-in type '{}' cannot be defined as a user record")                                                                           \
    M(SemanticBuiltIn, 12049, "built-in type '{}' is pre-declared; use '=' to define its implementation")                                                      \
    M(SemanticStyle, 12050, "C-style variadic '...' cannot be combined with a type parameter pack")                                                            \
    M(SemanticCall, 12051,                                                                                                                                     \
      "call argument {}: character/string family mismatch: cannot pass '{}' as '{}' (families are distinct types; use an explicit conversion)")                \
    M(SemanticCallArguments, 12052, "call arguments: number of parameters of the called function is unknown")                                                  \
    M(SemanticCallArgumentsNumber, 12053, "call arguments: number of parameters of the called method is unknown")                                              \
    M(SemanticCallArgumentsNumberOf, 12054, "call arguments: number of positions is unknown (variadic callee)")                                                \
    M(SemanticCannot, 12055, "cannot access members through a bound of type parameter '{}'; a single branch without a union or conjunction group is required") \
    M(SemanticCannotAnnotate, 12056, "cannot annotate a numeric literal with non-numeric type '{}'")                                                           \
    M(SemanticCannotAssign, 12057, "cannot assign a non-callable value of type '{}' to functional type '{}'")                                                  \
    M(SemanticCannotAssignType, 12058, "cannot assign a type '{}' to a value variable '{}'; use '::=' to declare a type alias")                                \
    M(SemanticCannotAssignTo, 12059, "cannot assign '{}' to '{}': closure types are nominal (different lambdas are different types)")                          \
    M(SemanticCannotAssignToConstant, 12060, "cannot assign to constant destructuring target '{}'")                                                            \
    M(SemanticCannotAssignToConstantField, 12061, "cannot assign to constant field '{}'")                                                                      \
    M(SemanticCannotAssignToConstantVariable, 12062, "cannot assign to constant variable '{}'")                                                                \
    M(SemanticCannotAssignToPinned, 12063, "cannot assign to pinned object '{}': its address is part of its identity")                                         \
    M(SemanticCannotAssignTypeTo, 12064, "cannot assign type '{}' to optional '{}' whose inner type was inferred as '{}'")                                     \
    M(SemanticCannotAssignTypeToWhose, 12065,                                                                                                                  \
      "cannot assign type '{}' to '{}' whose type was inferred as '{}'; the value types are not a closed set — use an explicit '{} :Any := _' to allow "       \
      "values of different types")                                                                                                                             \
    M(SemanticCannotAssignTypeToWhoseType, 12066,                                                                                                              \
      "cannot assign type '{}' to '{}' whose type was inferred as '{}'; the value types have no single by-value representation (related record types would "   \
      "be sliced) — annotate '{}' explicitly")                                                                                                                 \
    M(SemanticCannotBe, 12067, "@[{}@] cannot be applied to {}; it is only valid on a function declaration or a native type/template declaration")             \
    M(SemanticCannotCapture, 12068, "cannot capture exclusive-ownership value '{}' by reference; unique ownership is move-only")                               \
    M(SemanticCannotCaptureExclusive, 12069, "cannot capture exclusive-ownership value '{}' by value; lambda capture-by-value requires a copyable value")      \
    M(SemanticCannotCaptureFunction, 12070, "cannot capture function '{}' in a lambda; use '&{}' to take its address")                                         \
    M(SemanticCannotCaptureIn, 12071,                                                                                                                          \
      "cannot capture '{}' in a lambda: only automatic variables and parameters of the enclosing function can be captured; use the name directly for "         \
      "globals/statics")                                                                                                                                       \
    M(SemanticCannotCaptureSmart, 12072, "cannot capture smart reference '{}' by reference; capture the handle by value '[{}]'")                               \
    M(SemanticCannotCaptureType, 12073, "cannot capture type '{}' in a lambda")                                                                                \
    M(SemanticCannotConvert, 12074, "cannot convert '{}' to '{}': tensor element types differ")                                                                \
    M(SemanticCannotCopy, 12075, "cannot copy a reference '{}' into a value variable '{}'; use '*{}' to capture and access the value")                         \
    M(SemanticCannotCopyOptional, 12076, "cannot copy optional '{}' into non-optional '{}'; use an explicit optional access")                                  \
    M(SemanticCannotDeduce, 12077, "cannot deduce template parameter for operator '{}': conflicting deductions")                                               \
    M(SemanticCannotDeduceTemplate, 12078, "cannot deduce template parameter '{}' for operator '{}' from the operands")                                        \
    M(SemanticCannotDeduceTemplateParameters, 12079, "cannot deduce template parameters for operator '{}' from the operands")                                  \
    M(SemanticCannotDetermine, 12080, "cannot determine the type of the default value for parameter '{}'")                                                     \
    M(SemanticCannotDynamically, 12081, "cannot dynamically cast to the target: source is neither ':Any' nor a statically known subtype")                      \
    M(SemanticCastSourceUnsupported, 12650,                                                                                                                    \
      "cannot dynamically cast from '{}': dereference the reference first ('*') or cast a value, 'ptr', 'shared', or 'weak'")                                  \
    M(SemanticExactCastImpossible, 12602,                                                                                                                      \
      "exact cast '~~>' cannot succeed: the source's dynamic type can never equal the target (unrelated types, a base-type target, or a by-value source)")     \
    M(SemanticCannotInfer, 12082, "cannot infer the arithmetic element type of the range")                                                                     \
    M(SemanticCannotInferThe, 12083, "cannot infer the element type of the tensor construction; add an explicit element type annotation")                      \
    M(SemanticCannotInferTheElement, 12084, "cannot infer the element type of the tensor initializer; add an explicit element type annotation")                \
    M(SemanticCannotInferTheElementType, 12085, "cannot infer the element type of the tensor range initializer")                                               \
    M(SemanticCannotInferTheInner, 12086,                                                                                                                      \
      "cannot infer the inner type of optional '{}' from an optional assignment; use an explicit '{}? : Optional<...>' type")                                  \
    M(SemanticCannotInferTheInnerType, 12087,                                                                                                                  \
      "cannot infer the inner type of optional '{}' from an optional initializer; use '{} := ...' or an explicit '{}? : Optional<...>' type")                  \
    M(SemanticCannotInferTheLambda, 12088,                                                                                                                     \
      "cannot infer the lambda return type: 'return' values have different types ('{}' and the first return type); annotate the lambda return type "           \
      "explicitly")                                                                                                                                            \
    M(SemanticCannotInferTheTensor, 12089, "cannot infer the tensor element type for '{}'; annotate the initializer")                                          \
    M(SemanticCannotInferTheType, 12090,                                                                                                                       \
      "cannot infer the type of untyped '{} := _' from any assignment; annotate it ('{} :Any := _') or remove the declaration")                                \
    M(SemanticCannotInitialize, 12091, "cannot initialize a tensor from '{}': a tensor, a string or a dict is required")                                       \
    M(SemanticCannotInitializeAn, 12092,                                                                                                                       \
      "cannot initialize an exclusive (unique) reference '{}' from another exclusive reference; exclusive ownership is move-only - use swap 'a :=: b' or "     \
      "discard 'a :=: _'")                                                                                                                                     \
    M(SemanticCannotMake, 12093, "cannot make a non-const reference '{}' from a const reference; declare the target as const (e.g. '&^...' / `@[const@]`)")    \
    M(SemanticCannotMaterialize, 12094, "cannot materialize Optional type for '{}'")                                                                           \
    M(SemanticCannotMix, 12095, "cannot mix BigInteger/Rational with a floating-point number without an explicit cast")                                        \
    M(SemanticCannotMixNative, 12096, "cannot mix native and smart references: cannot assign '{}' to '{}'")                                                    \
    M(SemanticCannotMove, 12097, "cannot move/swap pinned object '{}': its address is part of its identity")                                                   \
    M(SemanticCannotResolve, 12098, "cannot resolve the character type argument of ':Str<...>'")                                                               \
    M(SemanticCannotStore, 12099,                                                                                                                              \
      "cannot store a native reference into variable '{}' defined in an outer scope; native references may only be stored into a new local variable of the "   \
      "current scope")                                                                                                                                         \
    M(SemanticCannotSwap, 12100, "cannot swap constant field '{}'")                                                                                            \
    M(SemanticCannotSwapNative, 12101, "cannot swap native references defined at different scope levels ('{}' and '{}')")                                      \
    M(SemanticCannotTake, 12102, "cannot take a mutable reference to an immutable value; use the const-reference operator '&^'")                               \
    M(SemanticCannotTakeReference, 12103, "cannot take a reference to a monopolistic 'unique' owner; use move/swap (':=:' / @move) instead")                   \
    M(SemanticCannotTakeThe, 12104,                                                                                                                            \
      "cannot take the address of generic function '{}': cannot deduce template arguments; specify explicit type arguments ('&:name<:T>') or an annotated "    \
      "target type")                                                                                                                                           \
    M(SemanticCannotTakeTheAddress, 12105, "cannot take the address of overloaded function '{}'; the target signature is ambiguous")                           \
    M(SemanticCannotUse, 12106, "cannot use Bool value in arithmetic '{}'; use an explicit integer type or a cast")                                            \
    M(SemanticCannotUseBool, 12107, "cannot use Bool value in arithmetic '{}'; use an explicit integer type or a cast")                                        \
    M(SemanticCannotUseFunction, 12108, "cannot use function '{}' (return value) in a precondition; use it only in a postcondition")                           \
    M(SemanticCannotWrite, 12109, "cannot write through a read-only reference: its target is immutable")                                                       \
    M(SemanticCaptured, 12110, "captured name '{}' is not declared in the enclosing scope")                                                                    \
    M(SemanticCapturing, 12111, "capturing the receiver ('$0') in a lambda is not supported")                                                                  \
    M(SemanticCasting, 12112, "casting a ':Any' value to a class type is not allowed via ':T(...)'; use '~> :T' (dynamic) or '~>? :T' (safe)")                 \
    M(SemanticChained, 12113,                                                                                                                                  \
      "chained comparison in a loop condition is not supported: the middle operand would be evaluated once instead of per iteration; store the comparison in " \
      "a variable first")                                                                                                                                      \
    M(SemanticCharacter, 12114,                                                                                                                                \
      "character/string family mismatch: a direct cast from '{}' to '{}' is not defined (convert with the family codecs "                                      \
      "toNarrow()/toWide()/toUtf8()/toUtf16()/toUtf32())")                                                                                                     \
    M(SemanticCharacterString, 12115,                                                                                                                          \
      "character/string family mismatch: cannot assign '{}' to '{}' (families are distinct types; use an explicit conversion)")                                \
    M(SemanticCharacterValue, 12116, "character value cannot be used in arithmetic '{}'; use an explicit conversion (e.g. :Int32(ch))")                        \
    M(SemanticCo, 12117, "co_await operand of type '{}' is not awaitable: expected a frame type marked @[coroutine(awaitable)@] or an @[awaitable@] type")     \
    M(SemanticCollection, 12118,                                                                                                                               \
      "collection literal mixes character/string families: '{}' and '{}' (families are distinct types; use an explicit conversion or a dynamic :Any element)") \
    M(SemanticConstant, 12119, "constant array field '{}' is not supported")                                                                                   \
    M(SemanticConstantField, 12120, "constant field '{}' requires a default value")                                                                            \
    M(SemanticConstructor, 12121, "constructor '{}' must not declare a return type")                                                                           \
    M(SemanticCoroutine, 12122, "coroutine combinator '{}' is only valid inside a function marked @[coroutine@]")                                              \
    M(SemanticCoroutineCombinator, 12123, "coroutine combinator '{}' requires at least one operand")                                                           \
    M(SemanticCoroutineDuplicate, 12124, "@[coroutine({})@]: duplicate capability")                                                                            \
    M(SemanticCoroutineFrame, 12125,                                                                                                                           \
      "@[coroutine(...)@]: frame capabilities are declared on the frame type declaration (@[coroutine(awaitable|yieldable)@]), not on a coroutine function")   \
    M(SemanticCoroutineFrameType, 12126, "coroutine frame type '{}' has no yield protocol: '|^| v |^|' requires a frame type marked @[coroutine(yieldable)@]") \
    M(SemanticCoroutineFrameTypeIs, 12127, "coroutine frame type '{}' is over Void: return with a value has no form (use 'return;')")                          \
    M(SemanticCoroutineFrameTypeProduces, 12128, "coroutine frame type '{}' produces values with '|^| v |^|': return with a value is not its protocol")        \
    M(SemanticCoroutineFrameTypeRequires, 12129, "coroutine frame type '{}' requires a return value: use return with a value (or a frame over Void)")          \
    M(SemanticCoroutineFunction, 12130,                                                                                                                        \
      "coroutine function '{}' must return a coroutine frame type (a type marked @[coroutine@], e.g. AsyncTask<T>): the declared return type is emitted as "   \
      "the C++ coroutine return type")                                                                                                                         \
    M(SemanticCoroutineIs, 12131, "coroutine {} is only valid inside a function marked @[coroutine@]")                                                         \
    M(SemanticCoroutineRequires, 12132, "coroutine {} requires an operand")                                                                                    \
    M(SemanticCoroutineUnknown, 12133, "@[coroutine({})@]: unknown capability (expected '{}' or '{}')")                                                        \
    M(SemanticDebug, 12134, "@_DEBUG_SCOPE_: {} (supported options: {})")                                                                                      \
    M(SemanticDeclaration, 12135, "declaration '{}' delegates to itself; bind the native C/C++ member on the right with ':= %{} ...;'")                        \
    M(SemanticDeclares, 12136, "@[{}@] declares a native async protocol (promise_type / operator co_await): {} has no C++ implementation to provide it")       \
    M(SemanticDefault, 12137, "default arguments are not supported for a {}")                                                                                  \
    M(SemanticDefaultArgumentsAre, 12139, "default arguments are not supported in a generic lambda")                                                           \
    M(SemanticDefaultValue, 12140, "default value type '{}' is not convertible to parameter '{}' of type '{}'")                                                \
    M(SemanticDefines, 12141, "'=' defines implementations of pre-declared built-in types; '{}' is not built-in")                                              \
    M(SemanticDefinition, 12142,                                                                                                                               \
      "definition of '{}' does not match the forward declaration: parameter types/template positions, return type or trust conditions differ")                 \
    M(SemanticDestructor, 12143, "destructor of '{}' must take no parameters")                                                                                 \
    M(SemanticDestructuring, 12144, "destructuring arity mismatch: {} element target(s) before rest but dictionary has {} element(s)")                         \
    M(SemanticDestructuringArity, 12145, "destructuring arity mismatch: {} element target(s) before rest but tuple has {} element(s)")                         \
    M(SemanticDestructuringArityMismatch, 12146,                                                                                                               \
      "destructuring arity mismatch: {} target(s) but dictionary has {} element(s); add '...' rest or adjust targets")                                         \
    M(SemanticDestructuringArityMismatchTarget, 12147, "destructuring arity mismatch: {} target(s) but tuple has {} element(s)")                               \
    M(SemanticDestructuringAssignment, 12148, "destructuring assignment target '{}' is not declared (use ':=' to create a variable)")                          \
    M(SemanticDestructuringRequires, 12149, "destructuring requires a tuple source (or use '...' for a dictionary spread)")                                    \
    M(SemanticDictKey, 12603, "dictionary key type '{}' is not supported; use a string or integer key")                                                        \
    M(SemanticDictDuplicate, 12528, "duplicate dictionary key '{}': dictionary element names must be unique")                                                  \
    M(SemanticCannotAssignNative, 12604,                                                                                                                       \
      "cannot assign '{}' to '{}': native template types are not identical (a different template or different type arguments cannot be mixed)")                \
    M(SemanticDuplicate, 12150,                                                                                                                                \
      "duplicate declaration '{}' (indistinguishable in C++: the same generated C++ name or the same native C++ signature; C++ cannot overload on return "     \
      "type)")                                                                                                                                                 \
    M(SemanticDuplicateDeclaration, 12151,                                                                                                                     \
      "duplicate declaration '{}' (indistinguishable in C++: the same generated C++ name or the same native C++ signature; C++ cannot overload on return "     \
      "type)")                                                                                                                                                 \
    M(SemanticDuplicateImplementation, 12152, "duplicate implementation of method '{}' in '='-definition of built-in type '{}'")                               \
    M(SemanticDuplicateImplementationOf, 12153,                                                                                                                \
      "duplicate implementation of method '{}' with the same parameter types in '='-definition of built-in type '{}'")                                         \
    M(SemanticDuplicateLambda, 12154, "duplicate lambda capture '{}'")                                                                                         \
    M(SemanticDuplicateParameter, 12155, "duplicate parameter '{}' in the declaration")                                                                        \
    M(SemanticDuplicateType, 12156, "duplicate type set branch start '{}'")                                                                                    \
    M(SemanticDynamic, 12157, "dynamic cast requires a type name on the right")                                                                                \
    M(SemanticEllipsis, 12158, "ellipsis in arguments is not supported for a {}")                                                                              \
    M(SemanticEllipsisIn, 12159, "ellipsis in arguments is not supported for generic function '{}'")                                                           \
    M(SemanticEllipsisInArguments, 12160, "ellipsis in arguments is not supported for generic operator '()' of type '{}'")                                     \
    M(SemanticEmpty, 12161, "empty namespace path in extended name search")                                                                                    \
    M(SemanticEnum, 12162, "enum '{}' has no member '{}'")                                                                                                     \
    M(SemanticEnumMember, 12163, "enum '{}' member types differ ('{}' vs '{}')")                                                                               \
    M(SemanticEnumMust, 12164, "enum '{}' must have at least one member")                                                                                      \
    M(SemanticError10, 12165, "{}")                                                                                                                            \
    M(SemanticError11, 12166, "{}")                                                                                                                            \
    M(SemanticError2, 12167, "{}")                                                                                                                             \
    M(SemanticError3, 12168, "{}")                                                                                                                             \
    M(SemanticError4, 12169, "{}")                                                                                                                             \
    M(SemanticError5, 12170, "{}")                                                                                                                             \
    M(SemanticError6, 12171, "{}")                                                                                                                             \
    M(SemanticError7, 12172, "{}")                                                                                                                             \
    M(SemanticError8, 12173, "{}")                                                                                                                             \
    M(SemanticExpansion, 12175, "expansion of '... <source>' is not implemented in this position")                                                             \
    M(SemanticExported, 12176, "exported {} uses file-private type '{}'")                                                                                      \
    M(SemanticExtended, 12177, "extended name search cannot be cancelled: it ends with the current scope; use a nested block to limit it")                     \
    M(SemanticExtendedTensor, 12178, "extended tensor indexing requires a statically known shape")                                                             \
    M(SemanticField, 12179, "field '{}' cannot be a forward declaration; use ':=' with no value ('{} := _')")                                                  \
    M(SemanticFieldIs, 12180, "field '{}' is required to exist, but its type is not declared in the bound; declare it as '{}: Type'")                          \
    M(SemanticFieldOf, 12181, "field '{}' of '{}' must have a resolvable type")                                                                                \
    M(SemanticFilling, 12182, "FILLING '... expr ...' requires a known number of positions (specify the array size or the callee signature)")                  \
    M(SemanticFreeCompound, 12183,                                                                                                                             \
      "free compound-assignment operator '{}' requires its receiver (first parameter) to be a mutable reference ('@[reftype(\"ref\")@]')")                     \
    M(SemanticFreeIncrement, 12184,                                                                                                                            \
      "free increment/decrement operator '{}' requires its receiver (first parameter) to be a mutable reference ('@[reftype(\"ref\")@]')")                     \
    M(SemanticFreeOperator, 12185, "free operator '{}' must be declared in the module of one of its parameter types (module isolation)")                       \
    M(SemanticFreeOperatorMust, 12186, "free operator '{}' must have at least one parameter of a user-defined type")                                           \
    M(SemanticFunction, 12187, "':Function<...>' accepts only type arguments; a value argument is not allowed")                                                \
    M(SemanticFunctionAlias, 12188, "function alias cannot target generic function '{}': template arguments are resolved at the call site")                    \
    M(SemanticFunctionAliasRequires, 12189, "function alias requires a target name ('g' or 'ns::g')")                                                          \
    M(SemanticFunctionIs, 12190, "function '{}' is overloaded; ellipsis in arguments is not supported")                                                        \
    M(SemanticFunctionIsThe, 12191, "':Function' is the builtin functional type constructor; write ':Function<:Ret, :P1, ...>'")                               \
    M(SemanticFunctionParameter, 12192, "function parameter pack '{}' requires a template parameter declared as '<T...>'")                                     \
    M(SemanticFunctionRequires, 12193, "':Function<...>' requires a return type as its first argument")                                                        \
    M(SemanticFunctionRequiresReturn, 12194, "':Function' requires a return type: write ':Function<:Ret, :P1, ...>'")                                          \
    M(SemanticFunctionSignature, 12195, "function signature may use at most one distinct type set; two different sets would need combined dispatch")           \
    M(SemanticFunctional, 12196, "functional return mismatch: cannot return '{}' as '{}'")                                                                     \
    M(SemanticFunctionalSignature, 12197, "functional signature mismatch: cannot assign '{}' to '{}'")                                                         \
    M(SemanticHolds, 12200, "{} holds an owning 'unique' reference to incomplete type '{}': the full definition is required")                                  \
    M(SemanticImplementation, 12201, "implementation member of built-in type '{}' must be a method")                                                           \
    M(SemanticImplementationOf, 12202, "implementation of built-in type '{}' is not defined; load the standard library (`\\std();`)")                          \
    M(SemanticImplementationOfBuilt, 12203, "implementation of built-in type '{}' must have a native C++ name")                                                \
    M(SemanticImplementationOfMethod, 12204, "implementation of method '{}' does not match its interface signature in built-in type '{}'")                     \
    M(SemanticImplementationOfMethodHas, 12205, "implementation of method '{}' has wrong constness vs the interface in built-in type '{}'")                    \
    M(SemanticIn, 12206, "in ':Function<...>' no parameter may follow the variadic parameter pack")                                                            \
    M(SemanticInFunction, 12207, "in ':Function<...>' the first argument is the return type; a parameter pack cannot stand there")                             \
    M(SemanticInFunctionThe, 12208, "in ':Function<...>' the variadic parameter pack must be the last argument")                                               \
    M(SemanticIndex, 12209, "{} index {} out of range (size {})")                                                                                              \
    M(SemanticInteger, 12210, "integer division '{}' is not supported for BigInteger/Rational")                                                                \
    M(SemanticIntegerLiteral, 12211, "integer literal '{}' does not fit the annotated type '{}'")                                                              \
    M(SemanticIntegerLiteralExceeds, 12212, "integer literal '{}' exceeds the range of Integer (Int64); use BigInteger or a Double (floating point)")          \
    M(SemanticInterface, 12213, "interface method '{}' of built-in type '{}' has no implementation in '='-definition")                                         \
    M(SemanticInternal, 12214, "internal compiler error (details printed above)")                                                                              \
    M(SemanticInternalError, 12215, "internal error during semantic analysis: {}")                                                                             \
    M(SemanticInvalid, 12216, "invalid connective '{}' in a type set: only ':', '~', '~~', '<~', '<~~' are allowed")                                           \
    M(SemanticIs, 12217, "{}: '...' is allowed only once")                                                                                                     \
    M(SemanticIsOut, 12218, "{} '{}' is out of range")                                                                                                         \
    M(SemanticLambda, 12219, "lambda capture '{}' conflicts with a parameter of the same lambda")                                                              \
    M(SemanticLeft, 12220, "left operand of '?.' must be an Optional<Record>, got '{}'")                                                                       \
    M(SemanticLeftOperand, 12221, "left operand of operator ?? must be an Optional<T>, got '{}'")                                                              \
    M(SemanticLogical, 12222, "logical '!' on '{}' requires a boolean conversion 'Bool(): Bool'")                                                              \
    M(SemanticLogicalOperator, 12223, "logical operator '{}' requires Bool operands, got '{}'")                                                                \
    M(SemanticLogicalRequires, 12224, "logical '!' requires Bool or a boolean-convertible operand, got '{}'")                                                  \
    M(SemanticMacro, 12225, "macro {} can only be used inside a function")                                                                                     \
    M(SemanticMatcher, 12226, "@[matcher(...)@] expects one argument - the name of a predicate function 'bool fn(T_value, T_pattern)'")                        \
    M(SemanticMatcherIs, 12227, "@[matcher(\"{}\")@]: '{}' is not a declared function; a matcher predicate must be declared before this match")                \
    M(SemanticMatcherIsNot, 12228, "@[matcher(\"{}\")@] is not applicable to type-matching operator '{}'; matcher overrides value comparison")                 \
    M(SemanticMatcherPredicate, 12229, "@[matcher(\"{}\")@]: predicate must return bool (got '{}')")                                                           \
    M(SemanticMatcherPredicateMust, 12230, "@[matcher(\"{}\")@]: predicate must take exactly 2 arguments (T_value, T_pattern), got {}")                        \
    M(SemanticMember, 12231,                                                                                                                                   \
      "member '{}' in '='-definition of built-in type '{}' is a forward declaration without implementation; provide a delegate ':= %name ...;' or ':= name "   \
      "...;'")                                                                                                                                                 \
    M(SemanticMemberIn, 12232,                                                                                                                                 \
      "member '{}' in '='-definition of built-in type '{}' is a forward declaration without implementation; provide a delegate ':= %name ...;' or ':= name "   \
      "...;'")                                                                                                                                                 \
    M(SemanticMemberIs, 12233, "member '{}' is already declared in this type")                                                                                 \
    M(SemanticMemberPointer, 12234, "member pointer 'mptr' requires a '<Class>::<MemberType>' annotation, got '{}'")                                           \
    M(SemanticMethod, 12235, "method '{}' marked '@[override@]' does not override a virtual method of a base class (same name and signature)")                 \
    M(SemanticMethodOf, 12236, "method '{}' of native template '{}' cannot be instantiated")                                                                   \
    M(SemanticMethodOfType, 12237, "method '{}' of type '{}' expects {} argument(s), got {}")                                                                  \
    M(SemanticMethodOfTypeIs, 12238, "method '{}' of type '{}' is overloaded; ellipsis in arguments is not supported")                                         \
    M(SemanticMore, 12239, "{}: more explicit elements ({}) than positions ({})")                                                                              \
    M(SemanticMultiple, 12240, "multiple type parameter packs are not supported (pack zipping is not implemented)")                                            \
    M(SemanticMust, 12241, "{}: '...' must be the last element")                                                                                               \
    M(SemanticMustReturn, 12242, "{} must return Void: a pthread body result cannot be delivered through join()")                                              \
    M(SemanticName, 12243, "name alias supports functions and values only; '{}' is not a value or function (use '::-' for types)")                             \
    M(SemanticNamed, 12244, "named arguments are not supported for a {}; use positional arguments")                                                            \
    M(SemanticNamedArgumentsAreNot, 12247, "named arguments are not supported when calling a functional value; use positional arguments")                      \
    M(SemanticNamedConstructor, 12248, "named constructor arguments are not supported for type '{}'")                                                          \
    M(SemanticNamedDefaultArgumentsAre, 12251, "named/default arguments are not supported with ellipsis for '{}'")                                             \
    M(SemanticNamedDefaultArgumentsAreNot, 12252, "named/default arguments are not supported with ellipsis for method '{}'")                                   \
    M(SemanticNamedOutcome, 12253, "named outcome '{}' is not a return label of the current function '{}'")                                                    \
    M(SemanticNamespace, 12254, "namespace alias '{}::' aliases itself")                                                                                       \
    M(SemanticNamespaceAlias, 12255, "namespace alias '{}::' is already bound in this scope")                                                                  \
    M(SemanticNamespaceAliasRequires, 12256, "namespace alias requires a namespace area target: write '{}:: :- ns::;'")                                        \
    M(SemanticNamespaceAliasRequiresBoth, 12257, "namespace alias requires both an alias and a target area")                                                   \
    M(SemanticNamespaceHas, 12258, "namespace '{}' has no names; extended search has no effect (check the spelling)")                                          \
    M(SemanticNamespaceNot, 12259, "namespace '{}' not found")                                                                                                 \
    M(SemanticNative, 12260, "native base class of '{}' must have a C++ name after '%'")                                                                       \
    M(SemanticNativeClass, 12261, "native class '{}' cannot mix native ('%name') and type (':Name') bases")                                                    \
    M(SemanticNativeClassField, 12262, "native class field '{}' must be a forward declaration (':= ...'): the class body is defined in the C++ header")        \
    M(SemanticNativeClassMember, 12263, "native class member '{}' must be a forward declaration (':= ...'): the class body is defined in the C++ header")      \
    M(SemanticNativeClassMust, 12264, "native class '{}' must have a non-empty C++ name (use a '%'-prefixed name)")                                            \
    M(SemanticNativeClassMustHave, 12265, "native class must have a non-empty name")                                                                           \
    M(SemanticNativeExport, 12266, "native export is applicable only to a free function or variable; a type declaration does not publish a C/C++ symbol")      \
    M(SemanticNativeExportIs, 12267, "native export is not applicable to class members ('{}'): use the owner type projection")                                 \
    M(SemanticNativeExportIsNot, 12268, "native export is not applicable to record fields ('{}'): use the owner type projection")                              \
    M(SemanticNativeExportIsNotApplicable, 12269, "native export is not applicable to record methods ('{}'): use the owner type projection")                   \
    M(SemanticStaticExportRef, 12526,                                                                                                                          \
      "export of static data member '{}' is not allowed: a non-owning reference would escape its lifetime (owning 'shared'/'unique' references and value "     \
      "types are allowed)")                                                                                                                                    \
    M(SemanticStaticExportMut, 12527, "export of static data member '{}' is not allowed: the member must be immutable (mark it '@[const@]')")                  \
    M(SemanticNativeField, 12270, "native field '{}' must have an explicit type in a forward declaration")                                                     \
    M(SemanticNativeImport, 12271, "native import of '{}' must declare an explicit return type: write 'name(...):T := %cpp ...;'")                             \
    M(SemanticNativeImportOf, 12272, "native import of variable '{}' must declare an explicit type: write '<name>:Type := %cpp ...;'")                         \
    M(SemanticNativeMethod, 12273, "native method '{}' must have a return type in a forward declaration")                                                      \
    M(SemanticNativeReference, 12274,                                                                                                                          \
      "native reference cannot be returned from a function when it may outlive a local object; annotate the local pointer (@[reftype(\"ptr\")@]), return the " \
      "call directly, or use a value/smart type")                                                                                                              \
    M(SemanticNativeReferenceCannot, 12275, "native reference cannot be stored in a static/global variable '{}' (lifetime escape)")                            \
    M(SemanticNested, 12276, "nested append '[]=' is not implemented yet: append is only allowed on a plain container")                                        \
    M(SemanticNo, 12277, "no matching operator '{}' for type '{}'")                                                                                            \
    M(SemanticNoMatching, 12278, "no matching operator '{}' for types '{}' and '{}'")                                                                          \
    M(SemanticNoMatchingOverload, 12279, "no matching overload for {}: {}")                                                                                    \
    M(SemanticNon, 12280,                                                                                                                                      \
      "non-local '{} := _' requires an explicit type annotation (e.g. '{} :Any := _'); the type cannot be inferred from assignments outside a function body")  \
    M(SemanticNothing, 12281, "{}: nothing to repeat with '...': no explicit elements before it")                                                              \
    M(SemanticOperand, 12282, "operand of '{}' must be an awaitable coroutine frame type (AsyncTask<T>), got '{}'")                                            \
    M(SemanticOperandType, 12283, "{}: operand type '{}' is incompatible with position type '{}'")                                                             \
    M(SemanticOperator, 12284, "operator '{}' cannot be declared as a class method")                                                                           \
    M(SemanticOperatorCannot, 12285, "operator '{}' cannot compare '{}' and '{}'")                                                                             \
    M(SemanticOperatorDereference, 12286, "operator '*' (dereference) requires a reference (shared/weak/unique/ptr), got '{}'")                                \
    M(SemanticOperatorIn, 12287, "operator '{}' in this form expects {} parameter(s), got {}")                                                                 \
    M(SemanticOperatorInThis, 12288, "operator '{}' in this form expects {} (prefix) or {} (postfix) parameter(s), got {}")                                    \
    M(SemanticOperatorIs, 12289, "operator '{}' is ambiguous: declared both as a member of '{}' and as a free function")                                       \
    M(SemanticOperatorIsAmbiguous, 12290, "operator '{}' is ambiguous for type '{}'")                                                                          \
    M(SemanticOperatorIsAmbiguousFor, 12291, "operator '{}' is ambiguous for types '{}' and '{}'")                                                             \
    M(SemanticOperatorIsNot, 12292, "operator '{}' is not implemented")                                                                                        \
    M(SemanticOperatorMust, 12293, "operator '{}' must be declared as a class method")                                                                         \
    M(SemanticOperatorMustHave, 12294, "operator '{}' must have an explicit return type")                                                                      \
    M(SemanticOperatorOf, 12295, "operator '[]' of '{}' is not available: the built-in implementation is not loaded")                                          \
    M(SemanticOperatorOfMust, 12296, "operator '[]' of '{}' must return a value")                                                                              \
    M(SemanticOperatorOfNative, 12297, "operator '{}' of native template '{}' cannot be instantiated")                                                         \
    M(SemanticOperatorOfType, 12298, "operator '()' of type '{}' expects {} argument(s), got {}")                                                              \
    M(SemanticOperatorOn, 12299, "operator ?? on '{}' is not supported yet: coalescing a reference Optional is not implemented")                               \
    M(SemanticOperatorPostfix, 12300, "operator '{}' postfix form requires an 'Int32' dummy parameter (emitted as C++ int)")                                   \
    M(SemanticOperatorRequires, 12301, "operator '{}' requires a numeric operand")                                                                             \
    M(SemanticOperatorRequiresAt, 12302, "operator '{}' requires at least {} parameter(s), got {}")                                                            \
    M(SemanticOperatorRequiresOperands, 12303, "operator '{}' requires operands of the same type, got '{}' and '{}'")                                          \
    M(SemanticOptional, 12304, "optional inner type mismatch: cannot assign '{}' to '{}'")                                                                     \
    M(SemanticOptionalMarker, 12305, "optional marker is not allowed on a call argument; declare the parameter as optional in the function signature")         \
    M(SemanticOverloaded, 12306, "overloaded native function '{}' is not supported: a C-linkage symbol cannot be overloaded (declare distinct names)")         \
    M(SemanticParameter, 12307, "parameter '{}' cannot declare a native name: use a trust identifier")                                                         \
    M(SemanticParameterWithout, 12308, "parameter '{}' without a default value follows a parameter with a default value")                                      \
    M(SemanticPointer, 12309, "pointer indexing requires an index")                                                                                            \
    M(SemanticPseudo, 12310,                                                                                                                                   \
      "pseudo-variable '$^' (result of the last operation) cannot be bound here: it must be used in a statement that directly follows a value-producing "      \
      "statement in the same block")                                                                                                                           \
    M(SemanticPseudoVariable, 12311,                                                                                                                           \
      "pseudo-variable '$^' (result of the last operation) cannot be used in an init-condition or its condition: store the value in a separate variable "      \
      "first and use that variable in the condition")                                                                                                          \
    M(SemanticPseudoVariableResult, 12312,                                                                                                                     \
      "pseudo-variable '$^' (result of the last operation): every path of the preceding composite statement must end with a value expression (a terminating "  \
      "statement also counts) - 'if' requires 'else', 'match' requires a default branch, and a loop requires an 'else' branch for the zero-iteration path")    \
    M(SemanticPseudoVariableResultOf, 12313,                                                                                                                   \
      "pseudo-variable '$^' (result of the last operation) has no preceding statement to capture; it must follow a value-producing statement")                 \
    M(SemanticPseudoVariableResultOfThe, 12314,                                                                                                                \
      "pseudo-variable '$^' (result of the last operation): the preceding statement produces no value to capture (void)")                                      \
    M(SemanticPseudoVariableResultOfTheLast, 12315,                                                                                                            \
      "pseudo-variable '$^' (result of the last operation): the preceding composite statement does not produce a value to capture")                            \
    M(SemanticQuantifier, 12316, "quantifier bound variable '{}' has an inferred type; declare it with an explicit type")                                      \
    M(SemanticQuantifierBound, 12317, "quantifier bound variable '{}' must be a variable declared earlier")                                                    \
    M(SemanticRange, 12318, "range operands cannot mix Bool with numeric types (Bool is logical, not arithmetic)")                                             \
    M(SemanticRangeOperands, 12319, "range operands have no common arithmetic type")                                                                           \
    M(SemanticRangeOperandsMust, 12320, "range operands must be an ordered arithmetic type (Int/Float/Rational/BigInteger)")                                   \
    M(SemanticRead, 12321, "read-only dereference '*^' is not supported for a user-defined operator '*'; use plain '*'")                                       \
    M(SemanticRecord, 12322, "record template '{}' cannot take a type parameter pack")                                                                         \
    M(SemanticRecordType, 12323, "record type must have a non-empty name")                                                                                     \
    M(SemanticReference, 12324, "reference-captured lambda cannot be a pthread body: capture the value ('[name]') or use a synchronized handle")               \
    M(SemanticReferenceOwnership, 12325, "reference ownership mismatch: cannot assign '{}' to '{}' (shared/weak and unique are different ownership axes)")     \
    M(SemanticReferenceParameter, 12326,                                                                                                                       \
      "reference parameter '{}' of {} must be marked '@[thread_safe@]' or carry a thread-safe access policy (AccessMutex/AccessRwMutex)")                      \
    M(SemanticReferencePointee, 12327, "reference pointee mismatch: cannot assign '{}' to '{}'")                                                               \
    M(SemanticReferencePointer, 12328,                                                                                                                         \
      "reference/pointer parameter '{}' of {} cannot cross the pthread boundary: a thread body accepts only value/shared/weak parameters (raw/native "         \
      "references and unique ownership are rejected)")                                                                                                         \
    M(SemanticReferenceVariable, 12329,                                                                                                                        \
      "reference variable '{}' has an explicit type without a reference kind; specify the reference kind in the type (after ':'), or omit the type to "        \
      "auto-deduce it from the initializer")                                                                                                                   \
    M(SemanticRequires, 12330, "'?.' requires a field name on the right")                                                                                      \
    M(SemanticRequiresKnown, 12331, "'...' requires a known number of positions (array size or callee signature)")                                             \
    M(SemanticRequiresAn, 12332, "'?.' requires an Optional<Record>; '{}' has no fields")                                                                      \
    M(SemanticRequiresInteger, 12333, "{} '{}' requires integer operands, got '{}' and '{}'")                                                                  \
    M(SemanticRest, 12334, "rest target '...' must be the last destructuring target")                                                                          \
    M(SemanticRestTarget, 12335, "rest target '{}...' reuses an existing variable; only the source itself may be reused (mutation idiom)")                     \
    M(SemanticRight, 12336, "'{}' right side must be a type, '{}' is not a type")                                                                              \
    M(SemanticShort, 12337,                                                                                                                                    \
      "short reference markers are not allowed in a function parameter type; use the explicit attribute @[reftype(\"...\")@] (&* -> \"shared\", &! -> "        \
      "\"unique\", &? -> \"weak\")")                                                                                                                           \
    M(SemanticShortReference, 12338,                                                                                                                           \
      "short reference markers are not allowed in a function return type; use the explicit attribute @[reftype(\"...\")@] (&* -> \"shared\", &! -> "           \
      "\"unique\", &? -> \"weak\")")                                                                                                                           \
    M(SemanticShortReferenceMarkers, 12339,                                                                                                                    \
      "short reference markers are only allowed in local scope; use the explicit attribute @[reftype(\"...\")@] on the module API (&* -> \"shared\", &! -> "   \
      "\"unique\", &? -> \"weak\")")                                                                                                                           \
    M(SemanticSliceViews, 12340, "slice views are unavailable: the 'SeqView' built-in is not registered (load the standard library)")                          \
    M(SemanticSpread, 12341, "spread append '[]= ...' is only supported for a dictionary container")                                                           \
    M(SemanticSpreadDestructuring, 12342, "spread destructuring source must be a dictionary (Dict), got a non-collection type")                                \
    M(SemanticStack, 12343, "@[stack_check({})@]: argument must be a non-negative integer (stack size in bytes)")                                              \
    M(SemanticStackCheck, 12344, "@[stack_check@] expects zero or one integer argument (stack size in bytes)")                                                 \
    M(SemanticStatic, 12345, "static dict index {} out of range (size {})")                                                                                    \
    M(SemanticStaticDict, 12346, "static dict index requires a compile-time known size (use d[expr] for dynamic access)")                                      \
    M(SemanticStaticMember, 12347, "static member '{}' is already declared in this scope")                                                                     \
    M(SemanticStaticMemberIs, 12348, "static member '{}' is already declared in this type")                                                                    \
    M(SemanticStaticType, 12349, "':$' (static type of the current context) is only valid inside a type body (class/record)")                                  \
    M(SemanticStrict, 12352, "strict identity '~~~' is not allowed in a type set")                                                                             \
    M(SemanticString, 12353,                                                                                                                                   \
      "string concatenation '{}' requires operands of the same string family; convert explicitly with toNarrow/toWide/toUtf8/toUtf16/toUtf32")                 \
    M(SemanticStringConcatenation, 12354, "string concatenation '{}' requires two string operands")                                                            \
    M(SemanticStringRepetition, 12355, "string repetition '{}' requires a string and an integer count")                                                        \
    M(SemanticStringValue, 12356,                                                                                                                              \
      "string value cannot be used with arithmetic operator '{}'; use '+' to concatenate, '*' to repeat, append/'[]=' to grow, or a format string")            \
    M(SemanticStruct, 12357, "Struct field '{}' cannot be constant (POD); use a Class or remove '^'")                                                          \
    M(SemanticStructField, 12358, "Struct field '{}' has a non-POD type; a POD Struct requires trivial standard-layout fields (use a Class)")                  \
    M(SemanticStructFieldMust, 12359, "Struct field '{}' must not have a default value (POD); use ':=' with no value ('{} := _')")                             \
    M(SemanticStructIs, 12360, "Struct '{}' is POD and cannot be used as a base")                                                                              \
    M(SemanticStructIsPod, 12361, "Struct '{}' is POD and cannot inherit")                                                                                     \
    M(SemanticStructuralBound, 12362, "structural bound pattern '{}' has no fields: a field bound requires at least one field")                                \
    M(SemanticStructuralBoundPattern, 12363,                                                                                                                   \
      "structural bound pattern '{}' has no public methods: a structural bound requires behavior (fields are expressed by a member list)")                     \
    M(SemanticStructuralBoundPatternMust, 12364, "structural bound pattern '{}' must be a record (class/struct) type")                                         \
    M(SemanticSwap, 12365, "swap ':=:' requires operands of compatible types, got '{}' and '{}' (values can be swapped via '*lhs :=: *rhs')")                  \
    M(SemanticSystem, 12366, "system name '{}' is reserved for compiler-generated entities")                                                                   \
    M(SemanticSystemName, 12367, "system name '{}' is reserved; only registered operator system functions may be declared")                                    \
    M(SemanticSystemNameLiteral, 12368, "system name literal is not a value")                                                                                  \
    M(SemanticTarget, 12369, "target '{}' is a function, not a namespace; extended search has no effect")                                                      \
    M(SemanticTargetIs, 12370, "target '{}' is a type, not a namespace; 'using namespace' accepts namespaces only (use '{}::member' for static members)")      \
    M(SemanticTargetIsValue, 12371, "target '{}' is a value, not a namespace; extended search has no effect")                                                  \
    M(SemanticTemplate, 12372, "template '{}' expects exactly one type argument")                                                                              \
    M(SemanticTemplateExpects, 12373, "template '{}' expects {} type argument(s), but {} provided")                                                            \
    M(SemanticTemplateParameter, 12374, "template parameter '{}' is not used in the signature")                                                                \
    M(SemanticTemplateParameterOf, 12375, "template parameter '{}' of a generic lambda is not deducible from its parameters")                                  \
    M(SemanticTemplateRequires, 12376, "template '{}' requires type arguments (e.g. {}<Int32>)")                                                               \
    M(SemanticTensor, 12378, "tensor arithmetic requires a numeric scalar operand")                                                                            \
    M(SemanticTensorComparison, 12379, "tensor comparison requires a numeric scalar operand")                                                                  \
    M(SemanticTensorDimension, 12380, "tensor dimension '{}' is out of range")                                                                                 \
    M(SemanticTensorElement, 12381, "tensor element type is specified by the initializer/annotation, not by ':Tensor(...)'")                                   \
    M(SemanticTensorFiller, 12382, "tensor filler '...' requires a known shape")                                                                               \
    M(SemanticTensorIndex, 12383, "tensor index must be an integer")                                                                                           \
    M(SemanticTensorIndexOut, 12384, "tensor index {} out of range (size {})")                                                                                 \
    M(SemanticTensorInitializer, 12385, "tensor initializer has {} element(s), but the declared shape requires {}")                                            \
    M(SemanticTensorInitializerIs, 12386, "tensor initializer is not rectangular")                                                                             \
    M(SemanticTensorInitializerShape, 12387, "tensor initializer shape does not match the declared shape")                                                     \
    M(SemanticTensorLogical, 12388, "tensor logical operator '{}' requires Bool tensor operands")                                                              \
    M(SemanticTensorLogicalOperator, 12389, "tensor logical operator '{}' requires two Bool tensor operands")                                                  \
    M(SemanticTensorOperands, 12390, "tensor operands have shapes that cannot be broadcast to a common shape")                                                 \
    M(SemanticTensorOperandsMust, 12391, "tensor operands must have the same element type")                                                                    \
    M(SemanticTensorRequires, 12392, "tensor requires {} index(es), but {} provided")                                                                          \
    M(SemanticTensorShape, 12393, "tensor shape dimensions must be integer literals")                                                                          \
    M(SemanticTensorSlice, 12394, "tensor slice requires a one-dimensional tensor")                                                                            \
    M(SemanticTensorTo, 12395, "tensor to string requires a one-dimensional tensor")                                                                           \
    M(SemanticThe, 12396, "the boolean conversion 'Bool' must be declared as a member of a type")                                                              \
    M(SemanticTheBound, 12397, "the bound of type '{}' has no field '{}'")                                                                                     \
    M(SemanticTheType, 12398,                                                                                                                                  \
      "the type of pack parameter '{}' must use exactly one type parameter declared with '...' (bare 'T...' or a zip pattern such as 'Ctor<T>...')")           \
    M(SemanticThread, 12399, "thread launch contract '@[thread@]' is not supported on a class member's parameter; use a free function")                        \
    M(SemanticThreadSafe, 12400, "'@[thread_safe@]' on '{}' contradicts access policy 'AccessSingleThread' (the object is confined to its own thread)")        \
    M(SemanticTrust, 12401, "trust condition(s) present; compile with -Wsolver=ignore to ignore them")                                                         \
    M(SemanticTrustConditions, 12402, "trust conditions cannot be attached to a type alias '{}'; declare a new type with '::='")                               \
    M(SemanticTuple, 12403, "tuple dynamic index is not supported: std::get requires a compile-time constant index")                                           \
    M(SemanticTupleHas, 12404, "tuple has no field '{}'")                                                                                                      \
    M(SemanticTupleIndex, 12405, "tuple index {} out of range (size {})")                                                                                      \
    M(SemanticTupleRest, 12406, "tuple rest target '{}...' cannot reuse an existing variable; tuple rest is not a mutation (unlike dictionary spread)")        \
    M(SemanticTupleArity, 12605, "tuple literal has {} element(s), but the declared tuple type expects {}")                                                    \
    M(SemanticTypeAnnotation, 12407, "type annotation on a rest target '{}...' is not supported; rest type is inferred")                                       \
    M(SemanticTypeCheck, 12408, "type-check operator '{}' requires a type name or a dict pattern on the right")                                                \
    M(SemanticTypeDeclaration, 12409, "type declaration must have a name on the left")                                                                         \
    M(SemanticTypeDefinition, 12410, "type definition must have a name on the left")                                                                           \
    M(SemanticTypeHas, 12411, "type '{}' has no field '{}'")                                                                                                   \
    M(SemanticTypeHasNo, 12412, "type '{}' has no method '{}'")                                                                                                \
    M(SemanticTypeHasNoOperator, 12413, "type '{}' has no operator '{}'")                                                                                      \
    M(SemanticTypeIs, 12414, "type '{}' is incompatible with optional '{}'")                                                                                   \
    M(SemanticTypeIsNot, 12415, "type '{}' is not a template")                                                                                                 \
    M(SemanticTypeIsNotDeclared, 12416, "type '{}' is not declared; use '::=' to create a new type")                                                           \
    M(SemanticTypeMatching, 12417, "type-matching operator '{}': alternative pattern belongs to a different variant type")                                     \
    M(SemanticTypeMatchingOperator, 12418, "type-matching operator '{}' requires a pattern")                                                                   \
    M(SemanticTypeMatchingOperatorRequires, 12419, "type-matching operator '{}' requires a type pattern")                                                      \
    M(SemanticTypeMust, 12420, "type '{}' must be narrower than the type set branch start")                                                                    \
    M(SemanticTypeMustHave, 12421, "type '{}' must have a definition")                                                                                         \
    M(SemanticTypeName, 12422, "type name from a runtime variable must be a string")                                                                           \
    M(SemanticTypeNameFunction, 12423, "type name 'Function' is reserved for the builtin functional type constructor ':Function<...>'")                        \
    M(SemanticTypeNot, 12424, "type '{}' not found")                                                                                                           \
    M(SemanticTypeOf, 12425, "type of '{}' is not resolved")                                                                                                   \
    M(SemanticTypeParameterIs, 12426, "type parameter '{}' is used as a pack expansion but is not declared with '...'")                                        \
    M(SemanticTypeParameterPackCannot, 12427, "type parameter pack '{}' cannot be used as a value in an expression")                                           \
    M(SemanticTypeParameterPackCannotBe, 12428,                                                                                                                \
      "type parameter pack '{}' cannot be used in a single-type position; expand it in a type-argument list (e.g. StdTuple<{}...>)")                           \
    M(SemanticTypeParameterPackExpansion, 12429, "type parameter pack expansion requires a type parameter")                                                    \
    M(SemanticTypeParameterPackMust, 12430, "type parameter pack must be the last parameter (non-trailing packs are not implemented)")                         \
    M(SemanticTypeParameterPackMustBe, 12431, "type parameter pack '{}' must be used as a trailing function parameter pack ('xs: {}...')")                     \
    M(SemanticTypeParameterPacks, 12432, "type parameter packs are only allowed as the trailing pack parameter ('xs: T...')")                                  \
    M(SemanticTypeParameterPacksIn, 12433, "type parameter packs in class templates are not implemented yet")                                                  \
    M(SemanticTypeParameterPacksInNative, 12434, "type parameter packs in native template classes are supported only for empty-body type synonyms")            \
    M(SemanticTypeSafe, 12435, "type-safe enum comparison requires both operands to be the same enum type")                                                    \
    M(SemanticTypeSetBranch, 12436, "type set branch '{}' overlaps branch '{}'; branch heads must be incomparable (from different type chains)")               \
    M(SemanticTypeSetCannot, 12437, "type set cannot start with '-'")                                                                                          \
    M(SemanticTypeSetMember, 12438, "type set member must name a type")                                                                                        \
    M(SemanticUnable, 12439, "unable to build Optional<target> for a safe cast")                                                                               \
    M(SemanticUnary, 12440, "unary '{}' requires a numeric operand")                                                                                           \
    M(SemanticUndefined, 12441, "undefined name '{}'")                                                                                                         \
    M(SemanticUndefinedName, 12442, "undefined name '{}' in alias target")                                                                                     \
    M(SemanticUnknown, 12443, "unknown base type '{}'")                                                                                                        \
    M(SemanticUnknownCatch, 12444, "unknown catch type '{}'")                                                                                                  \
    M(SemanticUnknownClass, 12445, "unknown class '{}' in member pointer annotation")                                                                          \
    M(SemanticUnknownField, 12446, "unknown field type '{}'")                                                                                                  \
    M(SemanticUnknownMember, 12447, "{} '{}': unknown member type")                                                                                            \
    M(SemanticUnknownMemberType, 12448, "unknown member type '{}' in member pointer annotation")                                                               \
    M(SemanticUnknownType, 12449, "unknown type '{}' in match pattern")                                                                                        \
    M(SemanticUnknownTypeAnnotation, 12450, "unknown type annotation '{}' on a literal")                                                                       \
    M(SemanticUnknownTypeArgument, 12451, "unknown type argument '{}' in ':Function<...>'")                                                                    \
    M(SemanticUnknownTypeArgumentIn, 12452, "unknown type argument '{}' in ':Function<...>'")                                                                  \
    M(SemanticUnknownTypeIn, 12453, "unknown type '{}' in match pattern")                                                                                      \
    M(SemanticUnknownTypeName, 12454, "unknown type name '{}' in type check")                                                                                  \
    M(SemanticUnsupported, 12455, "unsupported definition of type '{}': expected native class/template or record")                                             \
    M(SemanticUnsupportedElement, 12456,                                                                                                                       \
      "unsupported element in a structural pattern: only field members ('name', 'name: Type') are allowed; methods are declared by a class/interface pattern " \
      "('<~ :T')")                                                                                                                                             \
    M(SemanticUnsupportedReference, 12457, "unsupported reference sigil '{}' in type annotation")                                                              \
    M(SemanticUnsupportedType, 12458, "unsupported type alias definition")                                                                                     \
    M(SemanticUnused, 12459, "unused {} '{}' (aggressive lint)")                                                                                               \
    M(SemanticUses, 12460, "{} uses incomplete type '{}' by value; use a pointer/reference or provide the definition")                                         \
    M(SemanticValue, 12461, "value of type '{}' cannot be narrowed to '{}' (use cast :{}(expr))")                                                              \
    M(SemanticVariant, 12462, "variant '{}': alternative '{}' carries a payload; construct it as '{}.{}(...)'")                                                \
    M(SemanticVariantAlternative, 12463, "variant alternative '{}.{}' has no payload to extract")                                                              \
    M(SemanticVariantHas, 12464, "variant '{}' has no member '{}'")                                                                                            \
    M(SemanticVariantMember, 12465, "variant '{}': member '{}' is a type-level constant, not an alternative value")                                            \
    M(SemanticVariantMust, 12466, "variant '{}' must have at least one member")                                                                                \
    M(SemanticWalrus, 12467, "walrus declaration is not supported in this position; declare the variable first and use it")                                    \
    M(SemanticWith, 12468, "{} '{}' with the same parameter types is already declared in this type")                                                           \
    M(SemanticZip, 12469, "zip of multiple type parameter packs is not implemented; at most one pack is allowed")                                              \
    M(SemanticAccess, 12470, "access policy is only valid for reference kinds 'shared'/'weak', got '{}'")                                                      \
    M(SemanticArgumentDoesNotSatisfy, 12471, "argument does not satisfy the bound of {}: {}")                                                                  \
    M(SemanticArgumentType, 12472, "argument type is not a member of the parameter's type set bound in the call to {}")                                        \
    M(SemanticAttributeDeleter, 12473, "attribute 'deleter' accepts exactly one argument: the deleter type name")                                              \
    M(SemanticAttributeDeleterRequires, 12474, "attribute 'deleter' requires a deleter type parameter, e.g. @[deleter(FreeDeleter)@]")                         \
    M(SemanticAttributeDeleterRequiresAn, 12475,                                                                                                               \
      "attribute 'deleter' requires an explicit type annotation (the resource value type cannot be inferred); use '<name> : @[reftype(...)@] @[deleter(D)@] "  \
      "<Type> := <handle>'")                                                                                                                                   \
    M(SemanticAttributeIsOnly, 12476, "attribute '{}' is only valid for native non-owning views (ptr/ref/rref), got '{}'")                                     \
    M(SemanticAttributeIsOnlyValid, 12477, "attribute '{}' is only valid for owning reference kinds 'unique'/'shared', got '{}'")                              \
    M(SemanticAttributeLifetime, 12478, "attribute 'lifetime' accepts at most 2 arguments: area[, name]")                                                      \
    M(SemanticAttributeLifetimeArea, 12479, "attribute 'lifetime' area '{}' does not take a name argument")                                                    \
    M(SemanticAttributeLifetimeAreaRequires, 12480, "attribute 'lifetime' area '{}' requires a name as the second argument")                                   \
    M(SemanticAttributeLifetimeRequires, 12481, "attribute 'lifetime' requires an area argument, e.g. @[lifetime(self)@] or @[lifetime(param, x)@]")           \
    M(SemanticAttributeReftype, 12482, "attribute 'reftype' accepts at most 3 arguments: kind[, access_policy[, impl]]")                                       \
    M(SemanticAttributeReftypeRequires, 12483, "attribute 'reftype' requires a reference-kind parameter, e.g. @[reftype(\"ptr\")@]")                           \
    M(SemanticCallTo, 12484, "call to overloaded {} is ambiguous: {} matching candidates")                                                                     \
    M(SemanticCallToRequires, 12485, "call to {} requires template-aware resolution: a candidate has a type-pack parameter")                                   \
    M(SemanticCannotDeduceTemplateParameter, 12486, "cannot deduce template parameter for {}: conflicting deductions")                                         \
    M(SemanticCannotDeduceTemplateParameterFor, 12487, "cannot deduce template parameter '{}' for {} from the call arguments")                                 \
    M(SemanticCannotDeduceTemplateParametersFor, 12488, "cannot deduce template parameters for {} from the call arguments")                                    \
    M(SemanticCannotDeduceThe, 12489, "cannot deduce the parameter type from the type set bound of {} (the argument's type is not fixed)")                     \
    M(SemanticCannotInstantiate, 12490, "cannot instantiate the result of {}: a type parameter pack is not allowed in a single-type position")                 \
    M(SemanticImplementationClass, 12492, "implementation class is only valid for reference kinds 'shared'/'weak', got '{}'")                                  \
    M(SemanticImplementationClassRequires, 12493, "implementation class requires an explicit access policy (2nd argument), got kind '{}'")                     \
    M(SemanticMemberOf, 12495, "member '{}' of '{}' is {}")                                                                                                    \
    M(SemanticNoMatchingOverloadFor, 12496, "no matching overload for {} after argument binding")                                                              \
    M(SemanticNoMatchingOverloadForWith, 12497, "no matching overload for {} with {} argument(s)")                                                             \
    M(SemanticReferenceKindMismatch, 12499, "reference kind mismatch: variable{} is '{}' but its {} is '{}'")                                                  \
    M(SemanticTemplateArgument, 12500, "template argument does not satisfy a template parameter bound in the call to {}")                                      \
    M(SemanticTemplateArgumentDoes, 12501, "template argument does not satisfy the bound of parameter '{}' in the call to {}")                                 \
    M(SemanticUnknownDeleter, 12502, "unknown deleter type '{}' (expected a registered deleter type, e.g. FreeDeleter, or a native class)")                    \
    M(SemanticUnknownImplementation, 12503, "unknown implementation type '{}' (expected a type registered in the TypeSystem, e.g. a native class)")            \
    M(SemanticUnknownLifetime, 12504, "unknown 'lifetime' area '{}' (expected self/param/var/named/program/thread/scope/_)")                                   \
    M(SemanticUnknownReference, 12505, "unknown reference kind '{}'")                                                                                          \
    M(SemanticCannotCopyAn, 12506,                                                                                                                             \
      "cannot copy an exclusive (unique) reference '{}' into '{}'; exclusive ownership is move-only - use swap 'a :=: b' or discard 'a :=: _'")                \
    M(SemanticCannotInferTheLambdaReturn, 12507,                                                                                                               \
      "cannot infer the lambda return type: the body has both value and void 'return'; annotate the lambda return type explicitly")                            \
    M(SemanticCannotInferTheLambdaReturnType, 12508,                                                                                                           \
      "cannot infer the lambda return type: the returned type carries trust conditions; annotate the lambda return type explicitly")                           \
    M(SemanticCannotInferTheLambdaReturnTypeThe, 12509,                                                                                                        \
      "cannot infer the lambda return type: the type of an 'return' value is unknown; annotate the lambda return type explicitly")                             \
    M(SemanticCannotInitializeWeak, 12510,                                                                                                                     \
      "cannot initialize a weak reference from a value '{}'; weak requires an existing shared reference (use '&? <shared_var>')")                              \
    M(SemanticCannotSubstitute, 12511,                                                                                                                         \
      "cannot substitute template parameters into the return type (a type parameter pack is not allowed in a single-type position)")                           \
    M(SemanticDefaultValueFor, 12512, "default value for parameter '{}' may reference only parameters declared before it")                                     \
    M(SemanticDependent, 12513,                                                                                                                                \
      "dependent view '@[dependent@]' cannot be a field '{}' of '{}' (the view would outlive its owner); use a value or an owning/observing wrapper "          \
      "(shared/weak/unique)")                                                                                                                                  \
    M(SemanticMethodDoes, 12514,                                                                                                                               \
      "method '{}' does not exist in the base class / interface to be overridden by '@[override@]' in '='-definition of built-in type '{}'")                   \
    M(SemanticNativeReferenceIs, 12515, "native reference is not allowed in a function parameter; use a reference type attribute (@[reftype(...)@]) instead")  \
    M(SemanticOn, 12516, "{} '{}' on a reference is not allowed (no pointer/reference arithmetic); use '*{}' to capture and access the value")                 \
    M(SemanticTypeCarries, 12518,                                                                                                                              \
      "type '{}' carries trust conditions and cannot be auto-deduced; annotate the variable type explicitly (e.g. '{} :{} := ...')")                           \
    M(SemanticUnknownAccess, 12519,                                                                                                                            \
      "unknown access policy type '{}' for reference kind '{}' (expected a policy registered for this kind, e.g. AccessMutex for shared/weak)")                \
    M(SemanticReferenceMember, 12520,                                                                                                                          \
      "member access on reference '{}' is not allowed; dereference it explicitly first ('(*ref).field' or 'x := *ref; x.field')")                              \
    M(SemanticTemplateValueArgument, 12522, "template value argument must be an integer constant expression")                                                  \
    M(SemanticConstMethodMutatingCall, 12524, "mutating method '{}' cannot be called on a const receiver (C++ const-correctness)")                             \
    M(SemanticConstMethodWritesNonMutableField, 12525, "const method '{}' writes field '{}', which is not marked '@[mutable@]'")                               \
    M(SemanticSpecializationNoPrimary, 12531, "explicit specialization of '{}': no matching primary template found")                                           \
    M(SemanticNativeClassSpecialization, 12532, "explicit specialization of native class template '{}' is not implemented")                                    \
    M(SemanticConditionNotBool, 12533, "condition of '{}' must have a logical value (Bool or a boolean-convertible operand), got '{}'")                        \
    M(SemanticOptionalCondition, 12606,                                                                                                                        \
      "condition of '{}' must not use 'Optional' implicitly; write an explicit conversion ('!!opt', 'opt.has_value()' or ':Bool(opt)'), got '{}'")             \
    M(SemanticInclude, 12534, "malformed @[include@] argument '{}': an opening '<'/'\"' must be closed with the matching '>'/'\"'")                            \
    M(SemanticWeakToShared, 12535,                                                                                                                             \
      "cannot assign a weak reference '{}' to a shared reference '{}'; weak -> shared is an upgrade — dereference the weak ('*w') to obtain the owning "       \
      "shared reference")                                                                                                                                      \
    M(SemanticRepeatedBaseClass, 12536,                                                                                                                        \
      "base '{}' appears more than once in the inheritance of '{}' without '@[virtual@]'; repeated (diamond) inheritance requires virtual bases")              \
    M(SemanticDuplicateDirectBase, 12537, "base class '{}' specified more than once as a direct base class")                                                   \
    M(SemanticCharLiteral, 12538, "a string literal of {} character(s) cannot be used where '{}' is expected: exactly one character is required")              \
    M(SemanticNativeMemberType, 12539,                                                                                                                         \
      "native class member type '{}' must be a type alias ('::- T;'); a nested record/enum/variant has no C++ body on the import side")                        \
    M(SemanticUnknownMemberTypeOf, 12540, "type '{}' has no member type '{}'")                                                                                 \
    M(SemanticMemberTypeIsNot, 12541, "member type '{}' of '{}' is not implemented for this owner type")                                                       \
    M(SemanticMemberEquals, 12542,                                                                                                                             \
      "class member '{}' is assigned with '=' but is not declared; a member is declared with ':=' ('name:Type := <value>'). A single '=' assigns to an "       \
      "already "                                                                                                                                               \
      "existing member (inherited field or static member), which is not implemented yet")                                                                      \
    M(SemanticDowncastNonPolymorphic, 12543,                                                                                                                   \
      "downcast '~>'/'as' to '{}' requires a POLYMORPHIC source, but '{}' has no virtual method: add a '@[virtual@]' method to the source type (a C++ "        \
      "'dynamic_cast' on a non-polymorphic source does not compile)")                                                                                          \
    M(SemanticCannotDeduceTheIterableElement, 12544,                                                                                                           \
      "cannot deduce the element type of '{}': its argument type '{}' does not declare the required member type 'value_type'")                                 \
    M(SemanticNativeRefDeref, 12545,                                                                                                                           \
      "'*' is not applicable to a native reference 'ref': the reference already addresses the object — access it directly (e.g. 'r.field'), without "          \
      "dereference")                                                                                                                                           \
    M(SemanticDictWrite, 12607,                                                                                                                                \
      "':Dictionary' is read-only: keyed assignment 'd[k] = v' / 'd.k = v' is not supported; append named elements with 'd []= ... (name=value,);' "           \
      "(or 'd.extend((name=value,));'), or use 'std::unordered_map'/'std::map' for a mutable map")                                                             \
    M(SemanticArrayInitializer, 12546,                                                                                                                         \
      "array literal has {} element(s), but the declared fixed size requires {}; use '... expr ...' or '...' to fill the remaining positions")                 \
    M(SemanticBaseNoDefaultConstructor, 12547,                                                                                                                 \
      "base class '{}' has no default constructor; initialize it with a leading ':Base(args);' statement in the constructor of '{}', or add a "                \
      "default constructor or default field values to the base")                                                                                               \
    M(SemanticNativeReferenceField, 12548,                                                                                                                     \
      "native pointer/reference field '{}' is not supported in a trust class '{}' (a raw reference may outlive its owner); use a value, 'shared'/'weak', "     \
      "an arena index, or keep the class as a native '::-'-import")                                                                                            \
    M(SemanticNonConstRefTemporary, 12549,                                                                                                                     \
      "non-const reference parameter '{}' cannot bind to a temporary or const value; pass an lvalue or use a const reference "                                 \
      "('@[reftype(\"ref\")@] T^')")                                                                                                                           \
    M(SemanticSizeofArgument, 12550, "operator '{}' requires exactly one type or expression operand")                                                          \
    M(SemanticBaseInitializer, 12551, "base initializer '{}' must name a direct base class in a constructor")                                                  \
    M(SemanticStaticViewRequires, 12552, "attribute '@[static_view@]' is not satisfied by '{}': {}")                                                           \
    M(SemanticArgRefUnavailable, 12553, "positional argument reference '{}' is not available in this context")                                                 \
    M(SemanticSystemRefUnavailable, 12554, "system reference '{}' is not available in this context")                                                           \
    M(SemanticNamedBlockOutsideFunction, 12555, "named block '{}' is only allowed inside a function")                                                          \
    M(SemanticCodeBlockOutsideFunction, 12556, "unnamed code block is only allowed inside a function")                                                         \
    M(SemanticNamespaceBlockInFunction, 12557, "namespace block is not allowed inside a function")                                                             \
    M(SemanticRethrowOutsideCatch, 12558, "rethrow (`%|%`) is only allowed inside a catch block (no active exception to rethrow)")                             \
    M(SemanticBaseQualifiedFieldOutsideMember, 12559, "base-qualified field '{}' is only valid inside a member function")                                      \
    M(SemanticMultiDimArray, 12560, "multi-dimensional arrays are not implemented yet: they are translated as tensors (LibTorch)")                             \
    M(SemanticTensorElementUnknown, 12561, "tensor element type is unknown; annotate the initializer or use ':Elem[dims]'")                                    \
    M(SemanticTensorRequiresShape, 12562, "tensor type requires an element type and shape (use ':Tensor[dims](:Elem)')")                                       \
    M(SemanticTypeSetAsValue, 12563, "type set is allowed only as a type, not as a value")                                                                     \
    M(SemanticTypeSetStructuralValue, 12564, "type set '{}' has a structural branch and no C++ value representation")                                          \
    M(SemanticClosureInTypePosition, 12565, "a closure type has no C++ type name and cannot be used in this position")                                         \
    M(SemanticMemberRequirementValue, 12566, "member requirement has no C++ representation; it is allowed only as a structural pattern")                       \
    M(SemanticTypeSetMemberUnresolved, 12567, "cannot resolve the C++ type of a member of type set '{}'")                                                      \
    M(SemanticNestedTemplatedRecord, 12568, "nested templated record is not supported yet")                                                                    \
    M(SemanticExportNameUnreachable, 12569, "export name '{}' is not reachable from the enclosing namespace '{}'")                                             \
    M(SemanticCLinkageExportType, 12570, "C-linkage export '{}' requires C-compatible types (no C++ namespaces/templates)")                                    \
    M(SemanticCppAttrsOnNativeClass, 12571, "C++ attributes cannot be applied to native class '{}': no C++ declaration is generated for it")                   \
    M(SemanticComptimeStringConst, 12572,                                                                                                                      \
      "'@[comptime@]' is not applicable to string constant '{}': the owning string type is not constexpr-constructible; use a non-owning view `@[comptime@] "  \
      "{} : StrSpan := \"...\"` (or expose it via an exported function)")                                                                                      \
    M(SemanticVariadicOperator, 12573, "operator '{}' with a variadic '...' parameter cannot be represented as a C++ operator")                                \
    M(SemanticAppendUnsupported, 12574, "append '[]=' is not supported for container type '{}'")                                                               \
    M(SemanticNativeOperatorNoInfix, 12575, "native operator '{}' has no C++ infix form; bind the member to a free function with ':= %fn'")                    \
    M(SemanticPrintfWideFormat, 12576, "printf-style formatting of a wide string literal is not supported; use a narrow literal or std::format style")         \
    M(SemanticNativeTemplateCtorForm, 12577,                                                                                                                   \
      "constructor of native template '{}' requires the generic template form: write ':<Template><...>(...)' (the instance-alias name '{}' is not a "          \
      "constructor), or annotate the target with an explicit type")                                                                                            \
    M(SemanticNativeTemplateCtorInstance, 12578, "constructor of native template '{}' must produce a native template instance, got '{}'")                      \
    M(SemanticAssertCondition, 12579, "assert/verify requires a condition argument")                                                                           \
    M(SemanticAssertMessageLiteral, 12580, "assert/verify message must be a narrow (StrChar) or wide (StrWChar) string literal")                               \
    M(SemanticAssertFormatLiteral, 12581, "assert/verify format message must be a double-quoted string literal")                                               \
    M(SemanticTCharProvider, 12582, "TChar must be implemented as wchar_t, char16_t or char32_t (found '{}')")                                                 \
    M(SemanticAwaitOperand, 12583, "coroutine await has no operand")                                                                                           \
    M(SemanticCppStandardTooLow, 12584, "{} requires {} or newer, but the target C++ standard is {} (--cpp-standard)")                                         \
    M(SemanticCppStandardRemoved, 12585, "{} is deprecated or removed in {} and later, but the target C++ standard is {} (--cpp-standard)")                    \
    M(SemanticNestedTypeUnsupported, 12586, "nested type declaration is not supported in code generation")                                                     \
    M(SemanticVoidValueType, 12587, "type '{}' is a sentinel without a value representation and cannot be used as a value type")                               \
    M(SemanticStatementInValuePosition, 12588,                                                                                                                 \
      "a statement construct cannot be used as a value here; a block '{{ ... }}' is a statement, not an expression — assign the value inside the block or "    \
      "use an expression (e.g. the '$^' last-result pseudo-variable)")                                                                                         \
    M(SemanticIifArity, 12589, "intrinsic 'iif' requires exactly three positional arguments: condition, true-branch, false-branch; got {}")                    \
    M(SemanticIifNamed, 12590, "intrinsic 'iif' does not accept named arguments; pass the condition and both branches positionally")                           \
    M(SemanticIifVoid, 12591, "branch {} of 'iif' has no value (Void); both branches must be value expressions")                                               \
    M(SemanticIifBranches, 12592, "branches of 'iif' have incompatible types '{}' and '{}'; both must be convertible to a common value type")                  \
    M(SemanticIntegerLiteralRange, 12608, "integer literal '{}' is out of range for type '{}'")                                                                \
    M(SemanticSharedFromThisCall, 12609, "{}() takes no arguments")                                                                                            \
    M(SemanticSharedFromThisOnly, 12610, "{}() is available only inside a method of a class marked with '@[enable_shared_from_this@]'")                        \
    M(SemanticEnableSharedFromThisStruct, 12611, "'@[enable_shared_from_this@]' applies only to a complete ':Class' definition")                               \
    M(SemanticStringConversion, 12612,                                                                                                                         \
      "cannot pass 'StrChar' (trust::TString<char>) to native constructor '{}': 'StrChar' is not std::string; convert explicitly via ':std::string(s)'")       \
    M(SemanticWeakFromShared, 12613, "cannot implicitly convert shared '{}' to weak; create a weak reference explicitly with '&?' (e.g. 'w = &? x')")          \
    M(SemanticWeakRequiresShared, 12616, "weak reference requires a shared operand; got '{}'")                                                                 \
    M(SemanticPromoteRequiresUnique, 12638, "ownership promotion 'to_shared' requires a unique operand; got '{}'")                                             \
    M(SemanticDemoteRequiresShared, 12639, "ownership demotion 'to_unique' requires a shared operand; got '{}'")                                               \
    M(SemanticOwnershipConversionArgs, 12640, "{}() takes exactly one argument; got {}")                                                                       \
    M(SemanticOwnershipConversionConst, 12641, "cannot move a const reference in '{}()'")                                                                      \
    M(SemanticOwnershipConversionPolicy, 12642, "ownership conversion '{}' is not supported for '{}' (access policy is not convertible)")                      \
    M(SemanticReferenceMarkerNotExpression, 12617,                                                                                                             \
      "reference-kind marker cannot be used as an expression operator; create the reference at declaration or with '&'/'&?'")                                  \
    M(SemanticSelfToShared, 12614,                                                                                                                             \
      "cannot implicitly convert 'self' to owning '{}': that creates an independent copy and loses object identity; use '@[enable_shared_from_this@]' + "      \
      "'shared_from_this()', or copy explicitly")                                                                                                              \
    M(SemanticLockMismatch, 12615,                                                                                                                             \
      "cannot convert reference '{}' to '{}': access policy/lock differs (synchronized and plain references are different types); use the matching "           \
      "policy on both sides")                                                                                                                                  \
    M(SemanticMatchBindingOp, 12618, "match binding requires the type-matching operator '~'; operator '{}' does not narrow the scrutinee type")                \
    M(SemanticMatchBindingSingle, 12619, "match binding requires a single pattern in the case branch (pattern list with '||' has no single narrowed type)")    \
    M(SemanticMatchBindingPattern, 12620, "match binding requires a nominal type pattern (e.g. 'case(x:Derived)')")                                            \
    M(SemanticMatchBindingUnsupported, 12621, "match binding is not supported here: {}")                                                                       \
    M(SemanticMatchBindingUnreachable, 12622, "match binding is unreachable: type '{}' is not related to the scrutinee type '{}'")                             \
    M(SemanticMatchBindingName, 12623, "match binding name must be a simple local name (got '{}')")                                                            \
    M(SemanticContainerNotTemplate, 12624,                                                                                                                     \
      "attribute '@[container@]' applies only to a template declaration (native '::-', '=' implementation, or record template); '{}' cannot carry it")         \
    M(SemanticReleasesNotMethod, 12625, "attribute '@[releases@]' applies only to a method of a type; '{}' is not a method")                                   \
    M(SemanticFunctionAddressNonGeneric, 12626, "cannot use explicit template arguments with non-generic function '{}'")                                       \
    M(SemanticFunctionTemplateArgCount, 12627, "function '{}' expects {} template argument(s), but {} provided")                                               \
    M(SemanticCannotTakeAddressOfType, 12628, "cannot take the address of type '{}'")                                                                          \
    M(SemanticFunctionAddressDeduction, 12629, "cannot deduce template arguments for the address of generic function '{}' from the target type")               \
    M(SemanticFunctionAddressBound, 12630, "template argument for the address of generic function '{}' does not satisfy the bound: {}")                        \
    M(SemanticFunctionAddressMismatch, 12631, "the target type does not match the instantiated signature of function '{}'")                                    \
    M(SemanticFunctionTemplateArgUnresolved, 12632, "cannot resolve a template argument for function '{}'")                                                    \
    M(SemanticFunctionAddressNotFunction, 12633, "cannot take the address of '{}'; '&:' requires a function name")                                             \
    M(SemanticDefaultSelfReference, 12634, "default value for parameter '{}' must not reference 'self' (the default is evaluated outside the object context)") \
    M(SemanticDefaultLambdaParameterReference, 12635,                                                                                                          \
      "default value for lambda parameter '{}' must not reference other parameters (a C++ lambda default argument cannot refer to a parameter)")               \
    M(SemanticConstructorNamedNoTarget, 12636,                                                                                                                 \
      "named arguments for constructor of generic type '{}' require a concrete target type (e.g. ':T<...>(...)' or a typed variable)")                         \
    M(SemanticNoneUnsupported, 12637,                                                                                                                          \
      "the none literal '_' is valid only for 'Optional'/'shared'/'weak'/'unique' targets; target type '{}' cannot hold an empty value")                       \
    M(SemanticAtomicPointeeUnsupported, 12643,                                                                                                                 \
      "atomic<{}> is not supported: only value types and shared<T> (C++20 std::atomic<std::shared_ptr<T>>) are allowed")                                       \
    M(SemanticDeleterAccessPolicyUnsupported, 12644,                                                                                                           \
      "attribute 'deleter' is not supported on a synchronized reference (access policy present); use a plain 'shared' or manage the resource explicitly")      \
    M(SemanticRefContractRequires, 12645, "attribute 'ref_contract' requires an ownership argument (intrusive|shared|unique|weak|raw|ref|value)")              \
    M(SemanticRefContractUnknown, 12646, "attribute 'ref_contract' has unknown ownership '{}'")                                                                \
    M(SemanticRefContractRestricted, 12647, "attribute '@[ref_contract@]' applies only to a native import template or class ('::-'); '{}' cannot carry it")    \
    M(SemanticRefContractUnknownAxis, 12648, "attribute 'ref_contract' has unknown {} '{}'")                                                                   \
    M(SemanticRefContractGuardRequires, 12649, "attribute 'ref_contract' guard '{}' requires access 'guarded'")                                                \
    M(SemanticFinalMethod, 12656, "method '{}' marked '@[final@]' must be virtual ('@[virtual@]'/'@[override@]') or override a virtual base method")           \
    M(SemanticMethodIsFinal, 12657, "method '{}' overrides final method '{}' of base class '{}'")                                                              \
    M(SemanticBaseIsFinal, 12658, "cannot inherit from final class '{}'")                                                                                      \
    M(SemanticDotOperatorName, 12659, "operator '.' must be declared as '_dot_(name: StrChar): T' (the parameter must be StrChar)")                            \
    M(SemanticDotOperatorResult, 12660, "operator '.' of '{}' must return a concrete value type (not Void/unknown) for member '{}'")                           \
    M(SemanticDotOperatorNotCallable, 12661, "operator '.' of '{}' returned type '{}' for member '{}', which is not callable")                                 \
    M(SemanticExtensionConflictArgs, 12663, "free extension '{}' cannot be called with this receiver and arguments")                                           \
    M(SemanticExtensionQualifiedAmbiguous, 12664, "call '{}' is ambiguous between a static member and an instance method/extension")                           \
    M(SemanticRuntimeDispatchOpen, 12666,                                                                                                                      \
      "call '{}' on a statically undetermined receiver type '{}': runtime dispatch is not generated for an open set; use 'match' or an explicit cast")         \
    M(SemanticRuntimeDispatchIncomplete, 12667,                                                                                                                \
      "call '{}' on '{}' has no applicable implementation for alternative '{}'; cover all alternatives or use 'match'")                                        \
    M(SemanticRuntimeDispatchReturn, 12668,                                                                                                                    \
      "runtime dispatch of '{}' on '{}': implementation for alternative '{}' returns '{}' but alternative '{}' returns '{}' (return types must match)")        \
    M(SemanticRuntimeDispatchUnsupported, 12669, "call '{}' on '{}': runtime dispatch is not supported: {}")                                                   \
    M(SemanticRuntimeDispatchEmpty, 12671, "call '{}' on '{}': runtime dispatch has no enumerable alternatives")                                               \
    M(SemanticTypeNameConflictsWithNamespace, 12672,                                                                                                           \
      "type '{}' conflicts with namespace area '{}': a class/type cannot repeat the name of a namespace declared in the same scope")                           \
    M(SemanticExtensionReceiver, 12673,                                                                                                                        \
      "free function '{}' cannot be called through '.': receiver of type '{}' does not match parameter '{}' (only exact match, reference binding and base "    \
      "upcast are allowed)")                                                                                                                                   \
    M(SemanticSupersedeAttributeRequired, 12674,                                                                                                               \
      "type-scope extension '{}' of type '{}' matches member '{}' but is not marked '@[supersede@]'; add '@[supersede@]' to supersede the member or rename "   \
      "the extension")                                                                                                                                         \
    M(SemanticSupersedeNoTarget, 12675, "'@[supersede@]' on '{}' has no matching member '{}' of type '{}' to supersede")                                       \
    M(SemanticSupersedeNotMember, 12676,                                                                                                                       \
      "'@[supersede@]' applies only to a free function declared in the type's namespace area; '{}' is not a type member definition")                           \
    M(SemanticInstanceMemberWithoutReceiver, 12677,                                                                                                            \
      "instance member '{}' of '{}' requires an object; the implicit receiver is not available here (static method, lambda, or outside a method)")
TRUST_ERROR_SET(trust::semantic, ErrorId, SEMANTIC_ERROR_LIST)

#undef SEMANTIC_ERROR_LIST
