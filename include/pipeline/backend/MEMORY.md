# MEMORY.md

> scope: include/pipeline/backend (+ src/pipeline/backend)
> role: persistent-memory
> last_reviewed: 2026-12-15
> review_period: 30

## Architecture

Internal-подкаталог `pipeline`: контракт бэкенда (`backend.hpp` — value-типы запроса/результата стадии,
`StageOutputs {cpp, llvm, smt}`) и его реализации: декларативная таблица стадий `stages.hpp`
(`BackendKind` генерируется из `BACKEND_STAGE_LIST`, оркестратор `runBackendStages`) и стадии `Solver`,
`Verify`, `Cpp`, `Llvm`, стаб `Noop`; `checks`/`emit` — общие проверки и эмиссия. SMT-стадия опирается на `solver`,
C++-стадия — на `transpiler`, LLVM-стадия — на `llvmgen` (`llvmgen_lib` → `libtrust-llvm.so`).

## Facts and invariants

- **⚠ Контракт не знает `PipelineResult`:** стадия получает `BackendRequest` и пишет в `StageOutputs`;
  оркестратор переносит артефакты в свой агрегат. `StageOutputs` — value-контракт; стадия возвращает
  данные через него, а не через тип владельца (R12/R39).
- **⚠ Запрос стадии — target-слот:** `BackendRequest::{cpp, llvm, smt, verify, noop}` (`optional`); гейт фазы
  `Backends` = «запрошен хотя бы один слот». Единая конвенция «presence = request» для всех стадий.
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
- **⚠ Целевой triple LLVM-стадии — `BackendRequest::target->effectiveTriple()` (R37/E20):** стадия
  читает целевой контракт, `llvmgen` получает готовый effective triple; хост в бэкенде не
  вычисляется повторно (`TargetInfo::triple` может быть пустым).

## Decisions

- Бэкенд подключается ДАННЫМИ (таблица стадий + value-типы); новый бэкенд (напр. LLVM) добавляется строкой
  `BACKEND_STAGE_LIST`, а не `if`-веткой в `Pipeline`.

## Relations

- `transpiler` (`Cpp`), `solver` (`Solver`), `verify` (`Verify`), `ir` (HIR/MIR), `pipeline/run`, `analysis`,
  `driver` (`PipelineOpts`), `target`.
