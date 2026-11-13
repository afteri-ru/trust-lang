# MEMORY.md

> scope: include/pipeline/backend (+ src/pipeline/backend)
> role: persistent-memory
> last_reviewed: 2026-11-22
> review_period: 30

## Architecture

Internal-подкаталог `pipeline`: контракт бэкенда (`backend.hpp` — value-типы запроса/результата стадии) и
его реализации: декларативная таблица стадий `stages.hpp` (`BackendKind`, `BACKEND_STAGE_LIST`), оркестратор
`runBackends` и стадии `Solver`, `Verify`, `Cpp`, стаб `Noop`; `checks`/`emit` — общие проверки и
эмиссия. SMT-стадия опирается на `solver`, C++-стадия — на `transpiler`.

## Facts and invariants

- **⚠ Контракт не знает `PipelineResult`:** стадия получает `BackendRequest` и пишет в `StageOutputs`;
  оркестратор НАСЛЕДУЕТ `StageOutputs` и хранит свои артефакты. Стадия, которой нужен собственный
  агрегат, приводит к типу владельца (`dynamic_cast` + `EXPECT`).
- **⚠ Порядок стадий = строки `BACKEND_STAGE_LIST`:** `NoWork` не останавливает конвейер, `Error` — только
  при `stopOnFailure`; имена и полнота `BackendKind` производятся из того же x-macro.
- **⚠ Предпосылки проверяет конвейер:** `needsHir`/`needsMir` при `nullptr` в запросе дают внутреннюю
  ошибку (ICE-политика), а не тихий пропуск стадии. `BackendRequest::hir/mir` — невладеющие указатели.
- **Артефакты пишут сами стадии,** вызванные `Pipeline`; `solver` от `pipeline` не зависит.
- **⚠ Проверка необработанных атрибутов** — `checks` по HIR до/после кодогена; финальный
  `-Wunhandled-attr` идёт по HIR.
- **⚠ Целевой контракт стадии — `BackendRequest::target`, а не `PipelineOpts`:** значения платформы
  считаются ОДИН раз при создании контракта (`pipeline/run/target_options.hpp`), стадия читает
  `target->targetInfo()` и ничего не пересчитывает (R37/E20).

## Decisions

- Бэкенд подключается ДАННЫМИ (таблица стадий + value-типы); новый бэкенд (напр. LLVM) добавляется строкой
  `BACKEND_STAGE_LIST`, а не `if`-веткой в `Pipeline`.

## Relations

- `transpiler` (`Cpp`), `solver` (`Solver`), `verify` (`Verify`), `ir` (HIR/MIR), `pipeline/run`, `analysis`,
  `driver` (`PipelineOpts`), `target`.
