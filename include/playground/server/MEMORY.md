# MEMORY.md

> scope: include/playground/server (+ src/playground/server)
> role: persistent-memory
> last_reviewed: 2026-12-19
> review_period: 30

## Architecture

Ядро `trust-playground`: `PlaygroundServer` (сеть, accept-цикл, маршрутизация, композиция сервисов),
worker-режим (long-poll `/poll`, выполнение кода через `trust-lsp --json`, `/result`) и общие утилиты
сервера. Эндпоинты и протокол — `playground/README.md`.

## Facts and invariants

- **⚠ Режим задаётся флагом бинарника, а не отдельной сборкой:** `--playground` — балансировщик
  (вычислений не выполняет), worker-режим — исполнение кода.
- **Порядок инициализации полей `PlaygroundServer` = порядок объявления в `server.hpp`**
  (`-Wreorder-ctor` в проекте = ошибка).
- **⚠ Сетевые правила — единственный владелец `playground/http`:** `isLoopbackHost`/`isLoopbackOrigin`
  (разбор URL/Origin, IPv6 в скобках — внутренний `hostOfUrl`); `server` использует их, второй разбор запрещён.
- **Медиа-типы ответов — константы `playground/http/http.h`** (`kJsonContentType`/`kHtmlContentType`/
  `kTextContentType`); литералы по месту запрещены. `htmlEscape` — свободная функция `server/util.h`.

## Relations

- `playground/http`, `playground/limits`, `lsp` (`trust-lsp --json`), `playground/README.md`.
