# MEMORY.md

> scope: include/sourcemap/store
> role: persistent-memory
> last_reviewed: 2026-11-22
> review_period: 30

## Architecture

Хранение исходников/вывода: `FileEntry`, карта и prepend-буфер вывода (`Context::outputPrepend`).
Позиционные пространства и 1-based/0-based правило — `sourcemap/MEMORY.md`.

## Facts and invariants

- **⚠ `m_inputs/m_outputs` — `std::deque<FileEntry>`:** адреса `FileEntry` и их строковых буферов
  стабильны при росте. На буферы ссылаются `string_view` в Term/AST, поэтому входные файлы после
  `addSource` неизменяемы.
- **`SourceMap<FileIdx>`:** `fileEntryOf` — единственный внешний (const) доступ к записи файла; контейнеры
  файлов/маппингов protected, запись — только writer/reader; счётчики — `inputCount`/`outputCount`
  (одно имя на факт). Маппинги читаются через `mappingAt`/`rangesAtLine`.
- **`OutputBuffer`:** префиксы группируются по namespace, дубли подавляются.

## Relations

- `sourcemap` (ядро карты), `sourcemap/serialize`, `session` (`Context`), `diag`.
