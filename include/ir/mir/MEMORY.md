# MEMORY.md

> scope: include/ir/mir
> role: persistent-memory
> last_reviewed: 2026-11-21
> review_period: 30

## Architecture

MIR — analysis/verification IR (CFG-over-places): структура тела функции в семантическом порядке; не
вход кодогенерации (C++-бэкенд читает HIR), её потребители — flow-анализы и верификатор. `mir.hpp` (`MirOp`/`MirInstruction`:
`Declare`/`Read`/`Write`/`Move`/`Call`/`ScopeExit`/`Assert`/`Invariant`; `place` — ключ `PlaceTable`,
`site` — источник, `scope` — скоуп объявления/выхода, `projection` — lvalue поля/элемента).
`cfg.hpp` — CFG над MIR (`BasicBlockT`/`CfgT`, `buildCfg(FuncDecl, AttrPool)`, `buildMir(roots, AttrPool)`);
`mir/cfg.cpp` — построение, `mir/cfg_verify.cpp` — `verifyFlowModule`. Публичные заголовки — в корне
`ir/` (`cfg.hpp`, `places.hpp`, `place_root.hpp`, `dataflow.hpp`, `analysis_manager.hpp`).

## Facts and invariants

- **Вход CFG — только HIR:** сахар уже развёрнут lowering'ом; `SemicolonStmt` прозрачен, goto-метки
  разрешаются отложенно, `ScopeExit` вычисляется по снимкам стека скоупов.
- **Init-условия:** `buildIf/buildWhile/buildMatch` эмитят `m_init` (`Declare`/`Write`) ДО условия или
  scrutinee; else-if — вложенный `IfStmt`, строится рекурсивно через `buildStmt`.
- **⚠ `verifyFlowModule` — единственный структурный гейт MIR** (ICE-политика): потребители не
  перепроверяют форму. Недостижимые блоки не удаляются — помечаются `unreachable`.
- **`placeRoot(node)`** — корневое место (Ident/поле/элемент/`&`/`*`) по `resolvedDecl`.
- **`PlaceId`/`PlaceTable<Key>`** — плотные стабильные идентификаторы мест; порядок = порядок
  регистрации (параметры → блоки/элементы → …), поэтому кодирование solver'а байт-стабильно.
- **MIR строится ровно один раз** (`buildMir`); flow-анализы и верификатор получают готовый `MirModule`.
- **⚠ `HotnessModel` — read-model, не факт MIR:** `computeHotness` читает готовый `MirModule` и HIR-корни (R2):
  функция горячая при наличии обратного ребра CFG (цикла); подсказки `@[hot]`/`@[cold]` — факт ОБЪЯВЛЕНИЯ и
  читаются со ВСЕХ `FuncDecl`-узлов HIR (подсказка на forward-объявлении не теряется), `@[cold]` приоритетнее
  при конфликте разных узлов; обход блоков в порядке `id` (R42). Потребитель — `optimize` (cost-model), MIR не
  мутируется.

## Relations

- `ir/hir` (вход), `ir` (движок и публичные заголовки), `attrs` (`buildCfg` классифицирует
  readonly-цели), `semantic` (DA/dependent), `solver` (CFG/элементы/места).
