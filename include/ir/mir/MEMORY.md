# MEMORY.md

> scope: include/ir/mir
> role: persistent-memory
> last_reviewed: 2026-12-19
> review_period: 30

## Architecture

MIR — analysis/verification IR (CFG-over-places): структура тела функции в семантическом порядке; не
вход кодогенерации (C++-бэкенд читает HIR), её потребители — flow-анализы и верификатор. Два заголовка:
`mir.hpp` (инструкции MIR/`MirOp`, ключ места — `PlaceTable`) и `cfg.hpp` (CFG над MIR: `buildCfg`/
`buildMir`; `cfg.cpp` — построение, `cfg_verify.cpp` — `verifyFlowModule`). Публичные заголовки — в корне `ir/`.

## Facts and invariants

- **Вход CFG — только HIR:** сахар уже развёрнут lowering'ом; `SemicolonStmt` прозрачен, goto-метки
  разрешаются отложенно, `ScopeExit` вычисляется по снимкам стека скоупов.
- **Init-условия:** `buildIf/buildWhile/buildMatch` эмитят `m_init` (`Declare`/`Write`) ДО условия или
  scrutinee; else-if — вложенный `IfStmt`, строится рекурсивно через `buildStmt`.
- **`InitDone`** — маркер завершения инициализатора `VarDecl` (после выражения инициализации):
  единственный владелец момента активации представлений (dependent/weak); `Write` не перегружается
  ролью инициализации. DA/solver его игнорируют (значение уже учтено на `Declare`).
- **⚠ `verifyFlowModule` — единственный структурный гейт MIR** (ICE-политика): потребители не
  перепроверяют форму. Недостижимые блоки не удаляются — помечаются `unreachable`.
- **`placeRoot(node)`** — корневое место (Ident/поле/элемент/`&`/`*`) по `resolvedDecl`.
- **`PlaceId`/`PlaceTable<Key>`** — плотные стабильные идентификаторы мест; порядок = порядок
  регистрации (параметры → блоки/элементы → …), поэтому кодирование solver'а байт-стабильно.
- **MIR строится ровно один раз** (`buildMir`); flow-анализы и верификатор получают готовый `MirModule`.
- **⚠ `HotnessModel` — read-model, не факт MIR:** `computeHotness` читает готовый `MirModule` и HIR-корни ([fact.single-derivation]):
  функция горячая при наличии обратного ребра CFG (цикла); подсказки `@[hot@]`/`@[cold@]` — факт ОБЪЯВЛЕНИЯ и
  читаются со ВСЕХ `FuncDecl`-узлов HIR (подсказка на forward-объявлении не теряется), `@[cold@]` приоритетнее
  при конфликте разных узлов; обход блоков в порядке `id` ([determinism.reproducibility]). Потребитель — `optimize` (cost-model), MIR не
  мутируется.

## Relations

- `ir/hir` (вход), `ir` (движок и публичные заголовки), `attrs` (`buildCfg` классифицирует
  const-цели), `semantic` (DA/dependent), `solver` (CFG/элементы/места).
