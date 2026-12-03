# MEMORY.md

> scope: include/debug
> role: persistent-memory
> last_reviewed: 2026-11-22
> review_period: 30

## Architecture

Система отладки trust-lang через DAP-протокол (VSCode): `trust-dap` — DAP-сервер, драйвер `GdbDebug`
взаимодействует с GDB через **GDB/MI** (subprocess fork/exec; НЕ LLDB — нет зависимости). Публичного API у
компонента НЕТ (tool-компонент). Слои: `dap/` — DAP-команды, трансляция позиций trust↔C++, транспорт;
`gdb/` — сессия; `mi/` — запуск GDB/MI и чистый разбор строк.

## Facts and invariants

- **CLI-аргументы `trust-dap`: только `--project-dir`** (и `server[=<port>]`/`--gdb`). Все пути
  (`sourceFile`, `cppFile`, `targetFile`, `gdbPath`) передаются через DAP-запрос `launch`, НЕ через CLI —
  иначе сломалось бы делегирование путей из VSCode конфигурации.
- **Source-aware обработка и трансляция stop reason — `dap/MEMORY.md`.**
- **VSCode extension (Build pipeline):** сборка при F5 — в `resolveDebugConfiguration`
  (`withProgress`: transpile → compile → trust-dap). Временные файлы (`.cppt`, ELF) — в каталоге
  `trust.tempDir` (default `.trust`).
- **Зависимости:** `msgpack-c` (бинарная сериализация mapping), `nlohmann_json` (DAP JSON-RPC),
  `zlib` (сжатие source map).

## Relations

- `debug/dap`, `debug/gdb`, `debug/mi`, `sourcemap` (`SourceMapReader`), `vscode`.
