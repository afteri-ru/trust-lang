# MEMORY.md

> scope: include/debug/dap (+ src/debug/dap)
> role: persistent-memory
> last_reviewed: 2026-12-08
> review_period: 30

## Architecture

DAP-слой отладчика: обработка DAP-команд и трансляция позиций trust↔C++ через `trust::SourceMapReader`;
транспорт — интерактивный stdin/stdout и TCP (`server[=<port>]`, default 4711).

## Facts and invariants

- **⚠ Source map берётся из embedded ELF-секции `.debug_trust_map`** (`fromElf()`); внешние
  `.map`/`.trust` файлы НЕ используются.
- **⚠ Source-aware обработка (setBreakpoints/stackTrace):** тип файла — по расширению; `.src`-
  брейкпоинты транслируются через `SourceMapReader`, `.cppt` — напрямую в GDB; `sourceKind: "src"`
  (default) показывает trust-файлы с трансляцией, `"cpp"` — C++ `.cppt` с оригинальными номерами.
  Имена переменных от GDB (C++) транслируются в trust через `trustNameOf`.
- **DAP-совместимая трансляция stop reason:** `breakpoint-hit`→`"breakpoint"`,
  `end-stepping-range`→`"step"`, `signal-received`→`"exception"`.

## Relations

- `debug/gdb`, `debug/mi`, `sourcemap` (`SourceMapReader`).
