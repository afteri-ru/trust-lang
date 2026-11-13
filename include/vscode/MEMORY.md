# MEMORY.md

> scope: include/vscode
> role: persistent-memory
> last_reviewed: 2026-11-22
> review_period: 30

## Architecture

VS Code extension: trust-dap (DAP) и trust-lsp (LSP через vscode-languageclient). Пути к серверам —
`trust.dapPath`/`trust.lspPath`. Сборка при F5 — в `resolveDebugConfiguration` (preLaunchTask типа
`'trust-build'`, с `withProgress`: transpile → compile → trust-dap). Исходники расширения —
`extensions/trust-lang/`, грамматика — `syntaxes/`, упаковщик — `packager/`.

## Facts and invariants

- **⚠ trap: изоляция от clangd через language id `trusted-cpp`.** `.cppt`/`.hppt` отображаются на
  ОТДЕЛЬНЫЙ id, НЕ `cpp` (clangd параллельно падает на сгенерированном C++). `documentSelector`
  trust-lsp — `{trust, trusted-cpp}`; навигация `.src↔.cppt` — по расширению, не по id.
- **⚠ trap: fixits кладутся в `diagnostic.data`** (зарезервированное LSP-поле), НЕ в кастомное
  верхнеуровневое: vscode-languageclient сохраняет только стандартные поля + data.
- **⚠ trap: терминатор макроса — `@@@@` (4 `@`)** в грамматике; иначе scope не закрывается и
  проглатывает остаток файла.
- **⚠ trap: цветовая тема «Trust Language» самодостаточна** (генерируется `packager/merge_theme.py`,
  без `extends`); `configurationDefaults.textMateRules` — fallback. Новый scope синхронизировать в
  ОБОИХ списках.
- **Опции анализа:** `trust.shebangMode` (default env-after-shebang) → `--shebang-mode`; `trust.lspArgs`
  (массив) — доп. env-опции; общие опции trust-lsp принимает напрямую. Dev-флаги `trust.dev.*`:
  traceDAP/traceLSP/highlightRanges (default сброшен).

## Relations

- `vscode/packager` (сборка VSIX, версия, чистое дерево), `debug`, `lsp`, `include/vscode/syntaxes`.
