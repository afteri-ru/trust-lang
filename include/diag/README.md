# Diagnostic & Options

## Назначение

Диагностики (вывод ошибок/предупреждений с форматированием, подсчёт) и система именованных опций
(severity-диагностики и поведенческие feature-флаги, CLI-парсинг, стековый push/pop). Чистый слой:
не хранит исходники и не выполняет source-маппинг (это `sourcemap`), не предоставляет фасад `Context`
(это `session`).

## Особенности реализации

- **Диагностика** - форматированный вывод ошибок/предупреждений с визуальным подчёркиванием
  диапазонов, подсчёт количества ошибок.
- **Опции** - система именованных опций, поддержка push/pop. Severity-диагностики и feature-флаги
  объявляются ПЕР-КОМПОНЕНТНО через `TRUST_DIAG_SET`/`TRUST_FLAG_SET` (`diag/diag_set.hpp`); каждая
  компонента - свой enum в своём заголовке (`syntax/util/diag.hpp`, `semantic/diag.hpp`,
  `transpiler/emit/diag.hpp`, `diag/base_diags.hpp`). Единственный источник данных - пер-компонентный
  набор (enum + имя + help + severity + группы + категория). Регистрация - `Options::add<T>`/
  `Options::addFlag<T>` (метаданные через ADL). Управление: `-W<имя>[=severity]`, `-Wno-<имя>`,
  группы `-Wall/-Wextra/...`, `-Werror`; справка - `-Whelp`.
- **Диагностики-ошибки** - **СТАБИЛЬНЫЙ ЧИСЛОВОЙ код** с фиксированной severity: объявляются пер-компонентно
  `TRUST_ERROR_SET` (тот же заголовок компоненты, что и `TRUST_DIAG_SET`), запись `M(Name, id, "message")`
  (`id` — внешний `code`/sarif `ruleId` в ЕДИНОЙ записи `ErrorDesc{code, message}`; enum — ключ-индекс
  таблицы; `"message"` — владелец-таблица, call-site передаёт только аргументы), эмиссия —
  `DiagnosticEngine::reportError` (опции `-W` не применяются: errors не подавляемы, модель Clang/Rust).
  Внутренние note/fatal - `reportNote`/`reportFatal`. Эмиссия без id запрещена (перегрузка
  `report(Severity, range, fmt…)` объявлена `= delete`).
- **Пер-компонентная регистрация** - регистрация выполняется компонентом-владельцем на static-init
  через `diag/registry.hpp` (`registerDiagnostics`); базовая применяется при создании `Context`
  (`session`). Единая точка применения `-W` - `applyDiagnostics` (`driver`). `diag` остаётся листом
  (метаданные через ADL; не включает заголовки компонентов).
- **Изолированность** - используется всеми компонентами (lexer, parser, transpiler, debug, lsp),
  не зависит от них.
- **Вывод - сменный форматтер** (`diag/diag_formatter.hpp` + `diag/serialize/`): `--diagnostics-format=text|json|sarif`.
  Все форматы - проекции ЕДИНОЙ записи `DiagnosticEntry` (второй модели данных нет); локация
  декодируется единым `diag/diagnostic_location.hpp` (тем же и LSP). Детали - `serialize/MEMORY.md`.
- **Source-маппинг и хранение исходников** вынесены в `sourcemap`; фасад `Context` - в `session`.
