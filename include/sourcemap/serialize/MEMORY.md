# MEMORY.md

> scope: include/sourcemap/serialize
> role: persistent-memory
> last_reviewed: 2026-11-22
> review_period: 30

## Architecture

Чтение embedded source map (`reader` + `reader_codec`/`reader_lookup`) и msgpack-кодек; запись —
`writer*.cpp` в корне `src/sourcemap`. Позиционные пространства и ELF-источник — `sourcemap/MEMORY.md`.

## Facts and invariants

- **⚠ Формат несёт версию (поля `kFieldMajor`/`kFieldMinor` = `TRUST_VERSION_MAJOR/MINOR`);** читатель
  отвергает несовместимый формат (`sourceMapFormatCompatible`: major равен, minor не выше).
- **msgpack-типы нужны только reader-стороне:** writer объявляет reader вперёд и не включает msgpack.

## Relations

- `sourcemap/store`, `sourcemap` (ядро), `utils` (cache/file_io/elf/zstd), `debug` (чтение карты).
