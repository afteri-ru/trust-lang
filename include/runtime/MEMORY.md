# MEMORY.md

> scope: include/runtime
> role: persistent-memory
> last_reviewed: 2026-11-22
> review_period: 30

## Architecture

Рантайм входит в пакет `stdlib.trust`; публикуется под `@trust/…` (рантайм-примитивы) и
`@stdlib/builtin/…` (заголовки встроенных типов), версионируется с компилятором; `--no-stdlib` их НЕ
отключает (в отличие от загрузки реализаций `\std();`). `trust-runtime` несёт только скомпилированный код
(io/backtrace). Детали — `runtime/README.md`, каталог механизмов контракта представления — `runtime/trust/MEMORY.md`.

## Facts and invariants

- **⚠ `TypeId`/`QualType` — контракт представления:** единственное определение — `runtime/trust/type_state.hpp`;
  его идентичность — версия компилятора (межверсионной совместимости нет; см. `runtime/trust/MEMORY.md`).
- **⚠ `Group` — числовые значения контракта представления из единого перечня в `type_state.hpp`:** перечень (значения явные) —
  единственный источник `enum`; категории/трейты групп — компиляторная классификация в `types/group.hpp`.
- **⚠ Многоуровневая ссылочность — валидный ТИП, но пересечение уровней в ОДНОМ операторе запрещено**
  (цепочечного `ref.lock().lock()` нет).
- **⚠ `trust/tensor.hpp` — self-contained value type:** C ABI — `tensor_backend.hpp`, реализация — плагин
  `tensor_cpu`; torch-заголовков в публичном интерфейсе НЕТ (провайдер — `stdlib/tensor`).
- **GMP — внешняя зависимость:** её отсутствие обязано давать диагностику, а не ошибку линковки.
- **⚠ `@[include("@trust/<h>")]` на нативном классе** → on-use; для библиотечных — `@stdlib/<h>`.
- **Типы-обёртки (`trusted-cpp`, `trusted-cpp-sync`, `resource`, `outcomes`) — в `stdlib/core`;**
  заголовки встроенных типов — рядом со своими `.src`. Раскладка/исключения — Decisions ниже.

## Decisions

- **`runtime/torch/` — internal-подкаталог компилятора:** `TorchTensor` в пакет не входит, единственный
  потребитель — runtime-тесты.
- **Заголовки рантайм-МЕХАНИЗМОВ живут в `include/runtime/trust/`, публикуются как `trust/<h>.hpp`;**
  заголовки встроенных типов и тензора — рядом с `.src` (`stdlib/core/builtin/*.hpp`,
  `stdlib/tensor/*.hpp`). `${PROJECT_INCLUDE_DIR}/runtime` добавляется ТОЛЬКО `trust-runtime` и
  runtime-тестам. FAULT/EXPECT компилятора используют `trust::utils::formatMessage`, не `trust/assert.hpp`.

## Relations

- `runtime/trust` (каталог контракта представления), `stdlib/core` (заголовки библиотечных типов и зонтичный модуль),
  `types` (встроенность/предобъявление), `package` (доставка).
