# MEMORY.md

> scope: include/diag
> role: persistent-memory
> last_reviewed: 2026-11-22
> review_period: 30

## Architecture

Чистый слой диагностик и опций: `DiagnosticEngine` (вывод/подсчёт), `Options` (реестр severity-диагностик
и feature-флагов, ключ — cli-имя), `Severity`, механизм `TRUST_DIAG_SET`/`TRUST_FLAG_SET`. Source-маппинг —
`sourcemap`, фасад `Context` — `session`. Рендеринг — сменный форматтер (`diag_formatter.hpp` +
`serialize/`); локацию даёт единый `diagnostic_location.hpp`. Детали — internal-подкаталоги `engine/`,
`options/`, `registry/`, `decl/`, `serialize/` (MEMORY — `serialize/MEMORY.md`). Группировка опций —
`diag/OPTIONS.md`.

## Facts and invariants

- **⚠ Единая точка отчёта по опции — `DiagnosticEngine::reportWithOptions` (R31)** (свободная
  `diag::reportWithOptions` — ADL-free вход для компонентов без session): severity разрешается ОДИН раз,
  запись сохраняет cli-имя в `optName` — источник json `code`/sarif `ruleId`.
- **⚠ `DiagnosticEngine::m_diagnostics` — `std::deque`:** `report()` возвращает `DiagnosticEntry*`, к которому
  затем прикрепляется `fixit`; добавление Note-кадров не должно инвалидировать указатель. `vector` запрещён.
- **⚠ Реестр регистраций диагностик замораживается после первого `applyRegisteredDiagnostics` (E9):**
  регистрация допустима ТОЛЬКО на static-init; поздняя (`Context` уже создан) — ICE.
- **`duplicate-import`** — диагностика импорта/связывания (default Error); загрузка файла идемпотентна.
- **Лимит ошибок — свойство `DiagnosticEngine`** (default 20, 0 = без лимита): после N-й ошибки ОДНО
  внутреннее Note «too many errors emitted» в обход severity/minSeverity, далее все не-Fatal подавлены.
  `clear()` сбрасывает счётчик, лимит сохраняется.
- **Options — единая точка применения `-W`:** все потребители — через `applyDiagnostics → parseArgv`
  (scoped push/pop, агрегаты `-Wall/-Wextra`, `-Werror`).
- **Значения поведенческих опций — `diag/flag_values.hpp`:** `parseBoolFlagValue` (`""`/`on`/`off`) и
  `parseSizeValue` (неотрицательное целое; знак/нецифры/переполнение — ошибка).
- **⚠ Словарь значений value-флага — ПЕРЕЧИСЛЕНИЕ в метаданных флага, не текст:** компонента-владелец
  объявляет значения X-macro списком (enum + `std::to_array` имён) и передаёт последним аргументом
  `TRUST_FLAG_SET`; `Options::flagValuesByName` отдаёт `std::span<const std::string_view>`; текст для
  сообщения собирает единственная `joinFlagValues`. Второй таблицы «допустимых значений» быть не должно (R1).
- **⚠ `-Whelp*` — тема справки, а не флаг диагностики:** выставляют `Options::help_topic_`, печать — в
  `trustc.cpp` (diag не знает DSL/макросы). Сентинела `All` нет.
- **Пер-компонентные DiagId:** каждая компонента объявляет СВОЙ enum через `TRUST_DIAG_SET`/`TRUST_FLAG_SET`;
  метаданные — через ADL, поэтому `diag` остаётся листом.
- **Группы-агрегаты (clang-стиль):** центральный X-macro `WARN_GROUPS`; группа — только без `=value`
  (`deprecated` — и группа, и диагностика).
- **⚠ push/pop:** дельты хранят СТАБИЛЬНОЕ (литеральное) имя записи, а не переданный `string_view`.
- **⚠ Текст исходной строки — через `diag::SourceTextProvider`:** реализация — `session` (`Context`).
- **⚠ Рендеринг — сменный `DiagnosticFormatter`, владение у движка:** `DiagnosticEntry` — единственная
  модель данных (детали форматов — `serialize/MEMORY.md`). Невалидное значение формата — ошибка CLI.
- **⚠ Единый декодер локации — `diagnosticLocation`/`decodeRange`:** ловушка offset==0 — позиция «до
  начала файла» нерезолвима, декодер приравнивает её к отсутствующей (`valid()==false`).
- **cli-имена поведенческих флагов — `diag/flag_ids.hpp`;** **`diag::boolFlagSpelling(name, enabled)` —
  единственный форматтер `-f`/`-fno-`** (парсер и driver).
- **⚠ Стек контекста диагностики — у ДВИЖКА (`ContextScope`/`pushContext`/`popContext`, R30):** кадры
  снимаются RAII; ошибка внутри стека сопровождается Note-записями от внутреннего кадра к внешнему (R31).
  Диагностическое состояние контекста НЕ хранится в AST/узле.
- **⚠ Цепочка раскрытия макроса — те же Note-записи единой модели (R50), порождённые в `output()`:**
  источник — порт `SourceTextProvider::expansionChain(range)` (владелец — `sourcemap`); отдельного поля
  provenance нет; защита — `m_emittingChain`.

## Decisions

- Хранение исходников/маппинг вынесены в `sourcemap_lib`, фасад `Context` — в `session_lib`.

## Relations

- `sourcemap` зависит от `diag` (severity); `session` — от `diag`, `sourcemap`, `attrs`; `utils` (`errs`).
