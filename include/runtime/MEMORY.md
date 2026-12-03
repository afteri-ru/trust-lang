# MEMORY.md

> scope: include/runtime
> role: persistent-memory
> last_reviewed: 2026-12-06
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
- **⚠ `trust/tensor.hpp` — self-contained value type:** front C ABI — `stdlib/tensor_runtime.hpp` (codegen↔loader),
  плагинный ABI — `runtime/backends/tensor_backend.hpp` (loader↔плагин), ядро выбора (факты — типизированные
  поля единой таблицы `runtime/backends/tensor_backend_variants.def`) — `runtime/backends/tensor_backend_select.hpp`;
  реализация — always-built loader `tensor` (libtrust_tensor.so) + сменные плагины (торч; набор вариантов —
  та же in-code таблица, её же читает `cmake/vendor_deps.cmake`). Рантайм-поиск libtorch — loader'ом
  (стандартные пути + `TRUST_TENSOR_PATH`/`--trust:tensor-path=`). Torch-заголовков в публичном интерфейсе НЕТ
  (модуль `tensor` стандартной библиотеки).
- **⚠ Тензорный C ABI (front + plugin):** сравнения/логика (`eq..ge[_scalar]`, `logical_and/or`) дают Bool-тензор;
  поэлементные `neg/abs/exp/log/sqrt`, полные редукции `max/min/mean`, трансформации `transpose/flatten/squeeze/unsqueeze`,
  `select` (basic-indexing шаг), `to_sparse/to_dense` (dense↔COO) сохраняют dtype. Broadcast выполняет backend (torch);
  СТАТИЧЕСКУЮ форму результата выводит компилятор (`types/tensor_broadcast.hpp`).
- **GMP — внешняя зависимость:** её отсутствие обязано давать диагностику, а не ошибку линковки.
- **⚠ `@[include("@trust/<h>")]` на нативном классе** → on-use; для библиотечных — `@stdlib/<h>`.
- **Типы-обёртки (`trusted-cpp`, `trusted-cpp-sync`, `resource`, `outcomes`) — в `stdlib/core`;**
  заголовки встроенных типов — рядом со своими `.src`. Раскладка/исключения — Decisions ниже.

- **⚠ `trust/sequence_access.hpp` — единый ПРОВЕРЯЕМЫЙ доступ по индексу:** правило границ — ОДИН
  `trust::checkedIndex(index, size)` (отрицательный — от конца, выход — `std::out_of_range`); его
  используют `trust::seq_at(seq, i)` и view-типы `Span` (`StrSpan`/`ByteSpan`). `seq_at`-`constexpr`
  (compile-time индексация из `@[comptime]`); кодоген `[]` для built-in Array/Str эмитит его из привязки
  `kFreeFunction` (рантайм-символ `kSeqAt`).
- **⚠ `trust::SeqView<Elem>` + `trust::seq_slice(seq, start, stop)` — view-срез Array/Str:**
  представление (указатель+длина), НЕ владеет буфером (Rust `&v[a..b]`/Go `s[a:b]`). Срез `a[i..j]`
  даёт тип `SeqView<Elem>` (TrustLang-обёртка над `trust::SeqView`, генерируется кодогеном как
  native-шаблон `builtin/sequence_view.src`), элемент — через `[]`/`seq_at`. Время жизни view НЕ
  отслеживается `@[dependent]` (документированное ограничение: как C++ `string_view`).

## Decisions

- **`runtime/torch/` — internal-подкаталог компилятора:** `TorchTensor` в пакет не входит, единственный
  потребитель — runtime-тесты.
- **Заголовки рантайм-МЕХАНИЗМОВ живут в `include/runtime/trust/`, публикуются как `trust/<h>.hpp`;**
  заголовки встроенных типов и тензора — рядом с `.src` (`stdlib/core/builtin/*.hpp`,
  `stdlib/core/*.hpp`). `${PROJECT_INCLUDE_DIR}/runtime` добавляется ТОЛЬКО `trust-runtime` и
  runtime-тестам. FAULT/EXPECT компилятора используют `trust::utils::formatMessage`, не `trust/assert.hpp`.

## Relations

- `runtime/trust` (каталог контракта представления), `stdlib/core` (заголовки библиотечных типов и зонтичный модуль),
  `types` (встроенность/предобъявление), `package` (доставка).
