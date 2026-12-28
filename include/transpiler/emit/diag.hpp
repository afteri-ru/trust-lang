#pragma once

// Feature-флаги компонента transpiler (единый источник данных для них).
// TRUST_FLAG_SET генерирует trust::transpiler::FlagKind + ADL-доступы flagName/flagHelp/flagCategory.
// Severity-диагностики компонента объявляются ниже (TRANSPILER_DIAG_LIST): ошибка кодогенерации —
// диагностика владельца ([diag.single-model]: id отражает причину).

#include "diag/diag_set.hpp"
#include "diag/flag_ids.hpp"

// Severity-диагностики transpiler. `Codegen`: нарушение представимости собственного
// C++-представления (не валидность языка — пользовательские условия диагностирует semantic, [codegen.not-validator]).
#define TRANSPILER_DIAG_LIST(M)                                                                                                                                \
    M(Codegen, "transpiler-codegen", Error, "C++ code generation cannot represent a construct that passed frontend analysis", WG_None)                         \
    M(RecordPrivateFields, "record-private-fields", Warning,                                                                                                   \
      "A record with private fields is printed with public fields only; add an in-class reflection data() method to print private fields", WG_None)            \
    M(IndexUnchecked, "index-unchecked", Warning,                                                                                                              \
      "Subscript '[]' lowers to the native unchecked C++ 'operator[]'; bind '_getitem_' to a checked accessor or acknowledge it with '@[inbounds@]'", WG_None) \
    M(CppMacroIsolation, "cpp-macro-isolation", Warning,                                                                                                       \
      "Generated C++ isolates TrustLang identifiers from C/C++ macros of @[include] headers (push_macro/#undef, restored around raw C++ blocks and "           \
      "after the generated header); disable with -fno-macro-isolation to let include macros apply to generated code",                                          \
      WG_None)

TRUST_DIAG_SET(trust::transpiler, DiagId, TRANSPILER_DIAG_LIST)

// Регистратор транзилятора переиспользует список для авто-регистрации severity-опций.
#define TRANSPILER_DG_ADD_OPT(NAME, cli, sev, help, grp) opts.add(trust::transpiler::DiagId::NAME);

// Флаги, управляемые через `-W<name>`/`-Wno-<name>` (диагностические). Здесь — Assert и Backtrace.
#define TRANSPILER_W_FLAG_LIST(M)                                                        \
    M(Assert, "assert", "", DiagGroup::Codegen, "Emit assertions in the generated code") \
    M(Backtrace, "backtrace", "", DiagGroup::Codegen, "Emit backtrace info on abort")

// Полный список флагов транспилятора (для генерации enum/desc через TRUST_FLAG_SET).
// Comments включён в enum, но НЕ управляется через -W — только через -fcomments/-fno-comments
// (регистрируется отдельно через addFlagNonw; см. registrar в transpiler.cpp).
#define TRANSPILER_FLAG_LIST(M)                                                                                                                   \
    M(Comments, diag::flag_id::kComments, "", DiagGroup::Codegen, "Emit documentation comments in the generated C++")                             \
    M(OverflowCheck, diag::flag_id::kOverflowCheck, "", DiagGroup::Codegen,                                                                       \
      "Detect signed integer overflow in arithmetic (+,-,*,+=,-=,*=) and throw std::overflow_error")                                              \
    M(MacroIsolation, diag::flag_id::kMacroIsolation, "", DiagGroup::Codegen,                                                                     \
      "Isolate generated C++ from C/C++ macros of @[include] headers (push_macro/#undef); disable to let include macros apply to generated code") \
    TRANSPILER_W_FLAG_LIST(M)

TRUST_FLAG_SET(trust::transpiler, FlagKind, TRANSPILER_FLAG_LIST)

// TRANSPILER_W_FLAG_LIST намеренно НЕ #undef'ится: регистратор переиспользует его для авто-регистрации
// флагов-диагностик (`opts.addFlag(FlagKind::X, defval)`; дефолт задаётся внутри addFlag). Включение
// флагов по умолчанию (`opts.setEnabled(..., true)`) - отдельное действие (это состояние вкл/выкл,
// не value), остаётся в регистраторе.
#define TRANSPILER_FL_ADD_OPT(NAME, cli, defval, grp, help) opts.addFlag(trust::transpiler::FlagKind::NAME, defval);
