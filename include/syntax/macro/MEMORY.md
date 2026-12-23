# MEMORY.md

> scope: include/syntax/macro
> role: persistent-memory
> last_reviewed: 2026-12-19
> review_period: 30

## Architecture

Макропроцессор: `Macro` — реестр скоупов, алгоритмика — свободные функции (`macro_split`,
`macro_expander`, `macro_matcher`, `macro_validator`, `macro_arg_parser`); прагмы/предопределённые —
`pragma_evaluator`, `predef_macro`. Списки — x-macro `predef_macro_x.hpp`/`pragma_macro_x.hpp`.

## Facts and invariants

- **⚠ Базовый скоуп DSL неизменяем из файла:** скоуп 0 — DSL (`--dsl`/stdlib), скоупы 1+ — файлы.
  `EvalOpMacros`/`RemoveMacro` ОТКЛОНЯЮТ переопределение/расширение арности/удаление группы из скоупа 0
  (`isDslScopeGroup`, `-Wdsl-macro-redefined`, default Error; действует базовое тело). На этой
  неизменяемости держится точность интерфейсной проверки (`isBaseScopeGroup`).
- **⚠ В интерфейсе файла допустимы макросы базового скоупа DSL и предопределённые;** модульные — ошибка
  (`forbidFileInterfaceMacro`), причём диагностика ОТЛОЖЕНА до успешного разбора блока.
- **⚠ контекст-макросы С аргументами (`@_CHECK_AREA_`, `@_DEBUG_`, `@_DEBUG_SCOPE_`)** разбираются
  в `GetNextToken` ДО прагм: вызов стирается, вставляется ОДИН терм `MACRO_CONTEXT`. Guard
  `buf[0]->m_id == MACRO_CONTEXT` ОБЯЗАТЕЛЕН — иначе маркер снова во главе буфера и обрабатывается
  повторно. При `TRUST_TRACE_ENABLED == 0` debug-вызов стирается БЕЗ маркера + `Severity::Warning`.
  Валидация опций дампа — ЗДЕСЬ (реестр `utils/trace/trace_options.hpp`) с полным списком при ошибке.
- **⚠ `@_COUNTER_` — счётчик ЕДИНИЦЫ РАЗБОРА (`PredefMacroResolver::m_counter`, живёт в `Parser`):**
  в одном разборе инкрементируется, новый `Parser` начинает с 0 (семантика `__COUNTER__` per-TU в C/C++);
  повторный прогон в том же процессе (LSP) даёт тот же результат ([determinism.reproducibility]/[pipeline.process-owner]).
- **Атрибуты `@[...@]`: макро-имена внутри НЕ раскрываются** (`m_in_attr`) — иначе бесконечная рекурсия
  на keyword-макросах; явный `@`-макрос внутри атрибута — ошибка. Предохранители
  `kMacroExpansionLimit`/`kMacroNestingLimit` (самовоспроизведение идёт через границы чтений парсера).
- **⚠ `RAW_SEQUENCE`/`@_OPTION_SWITCH_` — raw-путь ДО грамматики:** `@_OPTION_SWITCH_` и `@_OPTION_IIF_`
  с ветками ``` ``...`` ``` обрабатываются в `GetNextToken` (`evalOption*Raw`) до `ParseTerm`
  (грамматика `RAW_SEQUENCE` не знает). Материализация — единственный `PragmaEvaluator::expandRawSequence`
  (`Scanner::ParseLexem` + диапазон = место прагмы). Невыбранные ветки в AST не попадают;
  default-метка `_`, дубликат метки/нет совпадения — ошибки ([diag.fail-closed]).
- **⚠ Стрингификация `@#` и склейка `@##` раскрывают предопределённый макрос в операнде ДО операции:**
  `expandMacros` (`macro_expander.cpp`) прогоняет `parser.predef().expandPredefMacro(...)` над операндом
  (ЛЕВЫМ и ПРАВЫМ у `@##`, и операндом `@#`), иначе в строку/склейку попало бы сырое имя макроса
  (`"@_MODULE_NAME_"`). Аргументы `@$…` подставляются как прежде (ключ `@$name`).

- **⚠ Литеральный терм `?` в сигнатуре макроса — НЕ-первым:** `?` (OPTIONAL) допустим как НЕ-первый
  терм имени (напр. `@@ as ? @@ ~>? @@@@;` → keyword-макрос `as?`); в `kDenyChars` его нет,
  `checkMacro` принимает `OPTIONAL`. Первым термом `?` быть не может (раскрытие стартует на
  `NAME`/`MACRO` — `ExpandTermMacro`), такой случай отвергает `checkMacro` (`MacroUnexpected`).

## Relations

- `syntax/parser` (`GetNextToken`), `syntax/term/term.h`, `session` (`Context::macro`), `utils/trace_options`.
