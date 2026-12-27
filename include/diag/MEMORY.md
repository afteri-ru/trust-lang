# MEMORY.md

> scope: include/diag
> role: persistent-memory
> last_reviewed: 2026-12-23
> review_period: 30

## Architecture

Чистый слой диагностик и опций: движок (вывод/подсчёт), реестр severity-диагностик и feature-флагов
(ключ — cli-имя), механизм `TRUST_DIAG_SET`/`TRUST_FLAG_SET`. Source-маппинг — `sourcemap`, фасад
`Context` — `session`. Рендеринг — сменный форматтер; локацию даёт единый `diagnostic_location.hpp`.
Детали — в MEMORY.md/internal-подкаталогах; группировка опций — `diag/OPTIONS.md`.

## Facts and invariants

- **⚠ Два класса диагностик, единый реестр в заголовке компоненты:** warnings/messages объявляются
  `TRUST_DIAG_SET` (id = `-W`-опция; severity настраивается через `Options`, подавляемы `-Wno-*`,
  эмиссия — `reportWithOptions`); **errors** объявляются `TRUST_ERROR_SET` (severity ОДИН раз
  фиксирована `Error`, НЕ `-W`-опция, не подавляемы — модель Clang/Rust), эмиссия —
  `DiagnosticEngine::reportError`. Оба набора — в ОДНОМ заголовке компоненты, id — в одном namespace.
  Внутренние note/fatal — `reportNote`/`reportFatal` (без кода: не самостоятельные диагностики).
- **⚠ Error-код — ОДНА запись `ErrorDesc{code, message}` ([fact.owner]):** массив `k<ENUM>Descs` — единственное
  хранилище внешнего числового id и текста-владельца; enum — КЛЮЧ-ИНДЕКС той же таблицы (не второй
  носитель кода). `errorCode`/`errorMessage` — тотальный O(1) доступ без поиска и fallback;
  call-site передаёт только аргументы формата. Значения enum — внутренние, внешний контракт — `code`.
- **⚠ Внешние error-коды — стабильный контракт:** эволюция только ДОБАВЛЕНИЕМ новых кодов; перенумерация
  или переиспользование существующего кода — ломающее изменение (CI/фильтры по `code`). Уникальность
  кодов проверяется тестом `DiagErrorCatalog.CodesUniqueAndMessagesPresent`, не системой сборки (§16).
- **⚠ Единая точка отчёта по опции — `DiagnosticEngine::reportWithOptions` ([diag.single-model])** (свободная
  `diag::reportWithOptions` — ADL-free вход для компонентов без session): severity разрешается ОДИН раз,
  запись сохраняет cli-имя в `optName` — источник json `code`/sarif `ruleId`.
- **⚠ `DiagnosticEngine::m_diagnostics` — `std::deque`:** `report()` возвращает `DiagnosticEntry*`, к которому
  затем прикрепляется `fixit`; добавление Note-кадров не должно инвалидировать указатель. `vector` запрещён.
- **⚠ Реестр регистраций диагностик замораживается после первого `applyRegisteredDiagnostics` ([pipeline.process-owner]):**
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
  сообщения собирает единственная `joinFlagValues`. Второй таблицы «допустимых значений» быть не должно ([fact.owner]).
- **⚠ `-Whelp*` — тема справки, а не флаг диагностики:** выставляют `Options::help_topic_`, печать — в
  `trustc.cpp` (diag не знает DSL/макросы). Сентинела `All` нет.
- **Пер-компонентные DiagId:** каждая компонента объявляет СВОЙ enum через `TRUST_DIAG_SET`/`TRUST_FLAG_SET`;
  метаданные — через ADL, поэтому `diag` остаётся листом.
- **Группы-агрегаты (clang-стиль):** центральный X-macro `WARN_GROUPS`; группа — только без `=value`
  (`deprecated` — и группа, и диагностика).
- **⚠ Позиционно-зависимые source-опции (`@_OPTION_*`, модель Clang DiagStateMap / GCC classifier):**
  `by_name_[].severity` — БАЗА (CLI/драйвер), source-прагмы её НЕ меняют. `@_OPTION_`/`PUSH`/`POP` дают
  иммутабельные overlays и таблицу переходов `(fileIdx, offset) → state`; `getByNameAt(name, range)`/`getAt(id, range)`
  (через `reportWithOptions`/`emitExplicit`) резолвят severity по локации диагностики → поздние проходы
  (`finalize` и др.) уважают локальную прагму. Файл без переходов/invalid range → текущее состояние (`getByName`);
  файлы изолированы. Стек `@_OPTION_PUSH_/POP_` восстанавливает и feature-флаги (снимок на push).
  ⚠ Терм прагмы в `Parser::GetNextToken` обязан получить РЕАЛЬНУЮ локацию вызова (токены буфера): `ParseTerm`
  пере-разбирает текст в синтетическом источнике «parselexem» (offset=1) — без восстановления переход
  записывался бы не в тот файл и локальное подавление не работало.
- **⚠ Текст исходной строки — через `diag::SourceTextProvider`:** реализация — `session` (`Context`).
- **⚠ Рендеринг — сменный `DiagnosticFormatter`, владение у движка:** `DiagnosticEntry` — единственная
  модель данных (детали форматов — `serialize/MEMORY.md`). Невалидное значение формата — ошибка CLI.
- **⚠ Единый декодер локации — `diagnosticLocation`/`decodeRange`:** ловушка offset==0 — позиция «до
  начала файла» нерезолвима, декодер приравнивает её к отсутствующей (`valid()==false`).
- **cli-имена поведенческих флагов — `diag/flag_ids.hpp`;** **`diag::boolFlagSpelling(name, enabled)` —
  единственный форматтер `-f`/`-fno-`** (парсер и driver).
- **⚠ Идентичность диагностики — РОВНО ОДНА:** `DiagnosticEntry::code` (`optional`; errors) XOR
  `optName` (cli-имя; warnings); note/fatal — ни того, ни другого. Инвариант проверяет `emitUser`
  (`EXPECT`). Класс идентичности определяется ОБЪЯВЛЕНИЕМ (реестром), а не эффективной severity:
  escalated warning (`report(Severity::Error, warning-id, …)`) сохраняет cli-имя и не получает число.
- **⚠ Явная severity сайта НЕ понижается опцией:** `emitExplicit` (для `report(sev, id, …)`)
  применяет `-W` только как подавление (`=ignore`) или повышение (напр. `-W<name>=error`); если
  явная `sev` ВЫШЕ, она сохраняется. Иначе диагностика с per-site override (`behavior=Error`) была
  бы понижена до дефолта опции и требование (блокирующая ошибка) терялось бы.
- **⚠ `reportError` форматирует текст владельца-таблицы:** рассинхронизация числа `{}` и аргументов —
  `FAULT` (управляемый ICE с кодом), а не необработанный `std::format_error`.
- **⚠ Стек контекста диагностики — у ДВИЖКА (`ContextScope`/`pushContext`/`popContext`, [diag.context-stack-owner]):** кадры
  снимаются RAII; ошибка внутри стека сопровождается Note-записями от внутреннего кадра к внешнему ([diag.single-model]).
  Диагностическое состояние контекста НЕ хранится в AST/узле.
- **⚠ Цепочка раскрытия макроса — те же Note-записи единой модели ([diag.expansion-provenance]), порождённые в `emitUser()`:**
  источник — порт `SourceTextProvider::expansionChain(range)` (владелец — `sourcemap`); отдельного поля
  provenance нет; защита — `m_emittingChain`.

## Decisions

- Хранение исходников/маппинг вынесены в `sourcemap_lib`, фасад `Context` — в `session_lib`.

- **⚠ Реестр error-таблиц — единый источник CLI-справки по кодам:** `TRUST_ERROR_SET` при static-init регистрирует УКАЗАТЕЛЬ на свою таблицу `k<Enum>Descs[]` (`registerErrorTable`); реестр (`registry.cpp`) хранит пары `(component, ErrorTable)`, копий нет ([fact.owner]). `forEachErrorTable` читают `trustc --print-error-codes`/`--explain <code>` (версия в шапке; запись `code/component/message`). Статический docs-каталог не заводится.

## Relations

- `sourcemap` зависит от `diag` (severity); `session` — от `diag`, `sourcemap`, `attrs`; `utils` (`errs`).
