# MEMORY.md

> scope: include/diag/serialize (+ src/diag/serialize)
> role: persistent-memory
> last_reviewed: 2026-11-22
> review_period: 30

## Architecture

Форматтеры диагностик — реализации `DiagnosticFormatter`: `TextFormatter` (по умолчанию), `JsonFormatter`
и `SarifFormatter` (SARIF 2.1.0, один run). Единственная точка создания — `makeDiagnosticFormatter`;
владение — у `DiagnosticEngine`. JSON-экранирование — `utils::escapeJson`.

## Facts and invariants

- **⚠ JSON/SARIF открываются конструктором и закрываются деструктором:** у движка нет сигнала «конец
  прогона»; границы держит время жизни форматтера (копирование запрещено, владение — `unique_ptr`).
- **Fixits:** json — `fixits`, sarif — `fixes`, сериализуются ВСЕ; SARIF `fix` — spec-валидный
  (`artifactChanges`/`replacements`/`deletedRegion`/`insertedContent`), локация fixit обязана
  резолвиться (иначе `EXPECT`). `writeFixitNote` — только TextFormatter.

## Decisions

- Поток вывода по умолчанию — `trust::errs()`. `Json`/`Sarif` принимают `std::ostream&` (default-аргумент);
  `TextFormatter` резолвит `errs()` В МОМЕНТ ЗАПИСИ — движок создаётся раньше `setErrs`. Инъекция потока
  (для юнит-тестов) есть у всех трёх.

## Relations

- `diag` (движок/`DiagnosticEntry`/`SourceTextProvider`/единый `diagnosticLocation`), `utils` (`errs`,
  `FAULT`, `escapeJson`).
