# MEMORY.md

> scope: include/lsp
> role: persistent-memory
> last_reviewed: 2026-12-24
> review_period: 30

## Architecture

`trust-lsp` — LSP-сервер: `TrustLsp` — диспетчер методов на stateless-сервисы; in-process транспиляция
через `Context` + `Pipeline::run`; транспорт stdin/stdout и TCP. Помимо LSP — playground-режимы `--json`
и `--html`/`--html-full`. Детали — `lsp/README.md`, `NAVIGATION.md`, `HTML.md`; сервисы и кэш документов —
`services/MEMORY.md`, встроенный каталог — `catalog/MEMORY.md`.

## Facts and invariants

- **⚠ Кэши документа — сервисное состояние LSP, не факты §4:** `CachedSource` и `cppToTrustCache_`
  принадлежат `DocumentManager`; запись — только через `putSource`/`putReverseMapping`/
  `clearReverseMappingsFor`/`clearAll` ([fact.owner]: одна зона записи). `didClose` кэш сохраняет (иначе ломается
  навигация при смене вкладок); shutdown — `clearAll`.
- **⚠ Нет текста — нет прогона:** если `didOpen` пришёл без буфера и файл не читается, транспиляция НЕ
  запускается; то же в auto-transpile на cache miss.
- **⚠ Ошибка handler'а — LSP-ошибка, не пустой успех:** `completion`/`codeAction` при исключении отвечают
- **⚠ Навигация по namespace/module/keyword — семантическая проекция (`ReferenceIndex`):** extension-namespace
  (`std::string::`) ведёт к определению класса в области его определения; импорт модуля — к файлу модуля; keyword-макросы
  (`return`/`if`/`while`) получают mapping на соответствующую строку `.cppt` (range keyword-вызова сохраняется в AST).
- **⚠ LSP работает с in-memory картой:** embedded `__debug_trust_source_map` в генерируемый `.cppt` не встраивается
  (`embed_source_map=false`); embedded-карта нужна только внешним потребителям (например trust-dap).

  `sendLspError(kLspInternalErrorCode)`, а не пустым списком.
- **⚠ TypeId резолвится ТОЛЬКО в реестре своего файла:** пользовательские типы пер-файловые, индексы
  могут численно совпадать у разных документов; TypeId в другую `CachedSource` не передаётся.
- **Диагностики публикуются по URI ФАЙЛА ЗАПИСИ** (кросс-файловый Note не теряется; запрошенный файл —
  последним); записи без локации и не-навигируемые источники пропускаются. URI с кросс-файловыми
  диагностиками принадлежит последнему опубликовавшему (`uriOwners_`) — чужой документ их не гасит.
- **⚠ Опции применяются ПО ИСТОЧНИКУ** (`applyAnalysisArgsBySource`, приоритет `opts_.shebangMode`):
  ошибка из шебанга — на строке шебанга, из окружения — в лог; ловушка `argv[0]` — как в `driver`.

## Relations

- `lsp/catalog` (`BuiltinCatalog`, диспетчер/транспорт), `lsp/services` (сервисы и кэш документов),
  `session` (`Context`), `symbols` (`SymbolIndex`), `pipeline` (проекции прогона), `driver` (опции).
