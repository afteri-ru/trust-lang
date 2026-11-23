# MEMORY.md

> scope: include/ir (public API)
> role: persistent-memory
> last_reviewed: 2026-11-22
> review_period: 30

## Architecture

IR-семейство производных представлений + движок анализов (namespace `trust::flow`):
- **HIR** — высокоуровневая печатная форма для бэкендов: `buildHir` (клон AST + lowering), `verifyHir`;
  вход кодогенерации и solver'а. HIR строится РОВНО один раз.
- **MIR/CFG** — analysis/verification IR (CFG-over-places): единственный вход flow-анализов и
  верификатора, НЕ вход кодогенерации (C++-бэкенд читает HIR).
- **Движок**: `dataflow.hpp` (worklist/fixpoint над `CfgT<Element>`), `analysis_manager.hpp`
  (топологический порядок).

Детали — `hir/MEMORY.md` (lowering, контракт `verifyHir`) и `mir/MEMORY.md` (состав `MirOp`, CFG,
`verifyFlowModule`, hotness).

## Facts and invariants

- **⚠ MIR — единственный вход flow-анализов и верификатора:** строится один раз (`buildMir`); вход CFG —
  ТОЛЬКО HIR (сахар развёрнут lowering'ом), AST не подаётся.
- **⚠ `verifyFlowModule`/**`verifyHir` — единственные структурные гейты представления** (ICE-политика);
  потребители не перепроверяют форму. Недостижимые блоки не удаляются — помечаются `unreachable`.
- **⚠ Порядок анализов наблюдаем:** `AnalysisManager` строит ТОПОЛОГИЧЕСКИЙ порядок (регистрация
  сохраняется для независимых); цикл/неизвестная зависимость — FAULT.
- **⚠ `PlaceId`/`PlaceTable` — общая идентичность места** с solver/flow; порядок = порядок регистрации,
  поэтому `.smt2` байт-стабилен; таблица живёт только на время кодирования.
- **`dataflow.hpp` генерик по `Element`:** движок не знает MIR; анализ — duck-typed класс
  (`State`/`direction`/`boundary`/`join`/`transfer*`), граф валидируется (`EXPECT`).
- **⚠ HIR — вход бэкендов, не SSA:** `if/while/match` структурированы; развёрнут только «сахар».
- **⚠ `origin`** — единственное хранимое соответствие AST↔HIR (nullptr у синтетических).

## Decisions

- **HIR и MIR — одно семейство в одном компоненте:** один структурный вход бэкендов (HIR), один вход
  flow/верификатора (MIR); лишняя компонента и link-ребро не нужны.
- **Namespace кода — `trust::flow`:** имя компонента (`ir`) и namespace намеренно не совпадают.
- Владелец фаз — `Pipeline`: semantic → buildHir → `verifyHir` → buildMir → `verifyFlowModule` →
  flow-анализы → бэкенды.

## Relations

- `ast` (узлы/clone/lowering), `session`, `diag` (ICE), `attrs` (`buildCfg` классифицирует readonly-цели),
  `semantic` (DA/dependent по MIR), `solver` (CFG/места), `transpiler` (HIR), `pipeline` (владелец фаз).
