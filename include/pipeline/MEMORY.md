# MEMORY.md

> scope: include/pipeline (public API)
> role: persistent-memory
> last_reviewed: 2026-11-23
> review_period: 30

## Architecture

Оркестратор компиляции — ЕДИНАЯ декларативная таблица фаз `PIPELINE_PHASE_LIST` (`run/phases.hpp`):
ReadParse → Semantic (ядро → `materializeArgCasts` → provider-gate → `verifyTypedAst`) → LowerHir
(`buildHir`→`verifyHir`) → BuildMir (`buildMir`→`verifyFlowModule`) → FlowAnalyses (DA → dependent; hotness
read-model) → Optimize → Finalize → Backends (`BACKEND_STAGE_LIST`). Оркестратор `runPhases` условий
реализации НЕ содержит. Прогон — `RunRequest` → `PipelineResult`; файлы артефактов пишет только
`Pipeline` и только по непустому target-пути (пустой — артефакт в памяти, LSP/playground). Сборку/линковку
C++ `pipeline` НЕ выполняет: он производит `.cppt`/`.hppt`, а `toolchain` вызывает `builddriver`
(E20/R34). Публичный API — `pipeline.hpp` (umbrella), `cli.hpp`, `commands.hpp`.

| internal-подкаталог | ответственность |
|---|---|
| `pipeline/backend/` | контракт стадий + реализации (C++/SMT/Verify), emit/checks |
| `pipeline/cli/`, `pipeline/commands/` | разбор argv, use-case команды поверх `Pipeline` |
| `pipeline/dsl/` | DSL-макросы, эффективные keywords |
| `pipeline/modules/` | модульные юниты, заголовки `.hppt`/`.cppt` |
| `pipeline/paths/` | расчёт путей build-каталога и артефактов |
| `pipeline/run/` | `RunRequest`/`PipelineResult`, фазы, оркестратор, single-file, LSP-режим |
| `pipeline/sourcemap/` | сохранение `.cppt` + встраивание source-map, ELF-секции |

## Facts and invariants

- **⚠ Активный пул строк прогона — на всё время жизни `Pipeline`** (`m_stringsScope`, включая ctor и
  `loadDslMacros` вне `run`): тексты/доки прогона принадлежат `Context::strings()`, процессный пул не
  задействован (E9).
- **⚠ Единый источник порядка фаз — `PIPELINE_PHASE_LIST`** (как `BACKEND_STAGE_LIST` для бэкендов);
  `FrontendSteps` — публичный ЗАПРОС (биты), не описание порядка. Гейты остановки фронтенда владеют
  фазы (детали — `run/MEMORY.md`).
- **⚠ При `errorCount>0` semantic/transpile после ParseAST НЕ запускаются;** `Optimize`/HIR также не
  строятся (стадия работает только на достоверном представлении). Фиктивные in-memory источники
  помечаются префиксом `@`.
- **⚠ `checkExportedGenericDeclarations` — пост-проход Pipeline:** exported generic без тела и без
  определения в ТОМ ЖЕ модуле — ошибка Trust, а не отложенная ошибка C++.
- **⚠ `PipelineResult::strings` — владение текстами:** `shared_ptr<StringInterner>` разделяется с
  AST/HIR/`SemanticModel`, держит тексты валидными после разрушения `Context`.
- **⚠ Один `Pipeline` — одна компиляция:** `run()` повторно запрещён (`m_hasRun` + `EXPECT`); per-run
  владельцы (`TargetContract`, `SourceMapWriter`, `ModuleLoader`) создаются конструктором и не
  сбрасываются вместе с `TypeSystem`.
- **⚠ Фронтенд цельно-программный, кеша разбора/семантики нет:** повторный `--run` коротко замыкается
  `tryRunCached` (ELF-секция `.debug_trust_hash`, драйвер `builddriver`). Персистентная сериализация
  интерфейсов (P3) не реализуется.
- **⚠ Артефакты стадий публикует оркестратор:** `backend::StageOutputs` — value-контракт (`cpp`/`smt`);
  `PipelineResult` получает артефакты переносом из него после конвейера (R12/R39).
- **⚠ Декомпозиция:** `pipeline.hpp` — только value-типы + forward declarations; встраиваемые ассеты —
  байтовые массивы (`.inc` из `cmake/embed_assets.cmake`), стандартный C++ (R47).

## Relations

- `semantic`, `transpiler`, `ir`, `solver`, `module_loader`, `symbols`, `driver`, `package`, `formatter`;
  диспетчеризация команд — `trustc.cpp`. НЕ зависит от `toolchain` (E20/R34). Детали — `run|backend|modules`.
