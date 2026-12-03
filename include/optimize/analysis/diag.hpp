#pragma once

// Диагностики и feature-флаги компонента `optimize` (единый источник данных).
// Семантика: проход выводит C++-тип неявно нетипизированного параметра из фактических типов
// аргументов на сайтах вызова. «Расширение» — относительно одноместного concrete: результат
// закрытого набора несравнимых типов (T2) или `trust::Any` (T3). Политика — ОДИН порог `arg-type-limit`.

#include "diag/diag_set.hpp"
#include "diag/flag_ids.hpp"
#include "optimize/analysis/level.hpp"

// `arg-type-widen` — audit: представление шире concrete (уровень/причина в тексте). Default Ignore.
// `arg-type-limit` — результат строго шире порога `arg-type-limit` (политика). Default Warning;
//   при явно заданном `-farg-type-limit` драйвер поднимает до Error (явный `-W…` побеждает).
// `arg-wide-arg` — причина в точке: аргумент вызова сам шире concrete и вызвал превышение порога.
#define OPTIMIZE_DIAG_LIST(M)                                                                                                                                 \
    M(ArgTypeWiden, diag::flag_id::kArgTypeWidenDiag, Ignore,                                                                                                 \
      "Representation of an untyped parameter is widened (a closed set of incomparable types or trust::Any); the level and reason are in the message",        \
      WG_None)                                                                                                                                                \
    M(ArgTypeLimit, diag::flag_id::kArgTypeLimitDiag, Warning, "Representation of an untyped parameter is wider than the configured arg-type-limit", WG_None) \
    M(WideArg, diag::flag_id::kArgWideArgDiag, Warning,                                                                                                       \
      "A call argument is itself wider than a concrete type and caused the representation to exceed the limit", WG_None)

TRUST_DIAG_SET(trust::optimize, DiagId, OPTIMIZE_DIAG_LIST)

// `-farg-type-limit=<concrete|variant|any>` — поведенческий value-флаг (НЕ диагностика):
// управляется только `-f`, поэтому регистрируется через addFlagNonw. Default: `variant`.
// Последний аргумент — ЕДИНСТВЕННЫЙ словарь значений: X-macro список уровней (`level.hpp`) в форме
// перечисления имён; его читают валидатор реестра, парсер стадии, текст ошибки драйвера и справка.
#define OPTIMIZE_FLAG_LIST(M)                                                                                          \
    M(ArgTypeLimit, diag::flag_id::kArgTypeLimit, "variant", DiagGroup::Analysis,                                       \
      "Maximum allowed widening of an untyped parameter representation: concrete | variant | any", kReprLevelNames)

TRUST_FLAG_SET(trust::optimize, FlagKind, OPTIMIZE_FLAG_LIST)

#define OPTIMIZE_DG_ADD_OPT(NAME, cli, sev, help, grp) opts.add(trust::optimize::DiagId::NAME);
// Значения value-флага приходят из ADL-метаданных (`flagValues`), поэтому здесь они не нужны.
#define OPTIMIZE_FL_ADD_OPT(NAME, cli, defval, grp, help, ...) opts.addFlagNonw(trust::optimize::FlagKind::NAME, defval);