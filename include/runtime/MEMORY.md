# MEMORY.md

> scope: include/runtime
> role: persistent-memory
> last_reviewed: 2026-12-29
> review_period: 30

## Architecture

Рантайм входит в пакет `stdlib.trust`; публикуется под `@trust/…` (рантайм-примитивы) и
`@stdlib/builtin/…` (заголовки встроенных типов), версионируется с компилятором; `--no-stdlib` их НЕ
отключает (в отличие от загрузки реализаций `\std();`). `trust-runtime` несёт только скомпилированный код
(io/backtrace). Детали — `runtime/README.md`, каталог механизмов контракта представления — `runtime/trust/MEMORY.md`.

## Facts and invariants

- **⚠ LLVM-бэкенд-шим — `src/runtime/llvm/runtime_print.cpp` (`trust::_llvm_print_cstr`)**: собирается
  Clang при сборке компилятора в статический `libtrust_llvm_rt.a` (C++-ABI, символ берётся через
  Clang-манглинг `llvmgen`); путь запечён в `trust/llvm_runtime.h`. Шим — отдельная цель
  `trust_llvm_rt`, не входит в `trust-runtime`.

- **⚠ `TypeId`/`QualType` — контракт представления:** единственное определение — `runtime/trust/type_state.hpp`;
  его идентичность — версия компилятора (межверсионной совместимости нет; см. `runtime/trust/MEMORY.md`).
- **⚠ `Group` — числовые значения контракта представления из единого перечня в `type_state.hpp`:** перечень (значения явные) —
  единственный источник `enum`; категории/трейты групп — компиляторная классификация в `types/group.hpp`.
- **⚠ Многоуровневая ссылочность — валидный ТИП, но пересечение уровней в ОДНОМ операторе запрещено**
  (цепочечного `ref.lock().lock()` нет).
- **⚠ `trust/tensor.hpp` — self-contained value type:** front C ABI — `stdlib/tensor_runtime.hpp` (codegen↔loader),
  плагинный ABI — `runtime/providers/tensor_provider.hpp` (loader↔плагин), ядро выбора (факты — типизированные
  поля единой таблицы `runtime/providers/tensor_provider_variants.def`) — `runtime/providers/tensor_provider_select.hpp`;
  реализация — always-built loader `tensor` (`libtrust_tensor.so`, линкуется `-ltrust_tensor`) + сменные
  плагины `libtrust-tensor-torch-<variant>-<major>.so` (+ versionless симлинк; `major` = релизная серия,
  единая нумерация; плагины ставятся РЯДОМ с исполняемыми файлами — без отдельного подкаталога; набор
  вариантов — та же in-code таблица, её же читает `cmake/vendor_deps.cmake`). Раскладку плагинного
  интерфейса ловит `ProviderAbi::struct_size` (fingerprint при dlopen). Рантайм-поиск libtorch — loader'ом
  (стандартные пути + `TRUST_TENSOR_PATH`/`--trust:tensor-path=`). Torch-заголовков в публичном интерфейсе НЕТ
  (модуль `tensor` стандартной библиотеки). **⚠ Термин «backend» зарезервирован за КОМПИЛЯЦИОННЫМИ
  стадиями (`pipeline/backend`, §3.F [pipeline.declarative]/[backend.boundary-by-tool]); сменный модуль тензора — ПРОВАЙДЕР реализации типа
  `Tensor`, а не бэкенд компиляции.**
- **⚠ Тензорный C ABI (front + plugin):** сравнения/логика (`eq..ge[_scalar]`, `logical_and/or`) дают Bool-тензор;
  поэлементные `neg/abs/exp/log/sqrt`, полные редукции `max/min/mean`, трансформации `transpose/flatten/squeeze/unsqueeze`,
  `select` (basic-indexing шаг), `to_sparse/to_dense` (dense↔COO) сохраняют dtype. Broadcast выполняет provider (torch);
  СТАТИЧЕСКУЮ форму результата выводит компилятор (`types/tensor_broadcast.hpp`).
- **GMP — внешняя зависимость:** её отсутствие обязано давать диагностику, а не ошибку линковки.
- **⚠ `@[include("@trust/<h>")@]` на нативном классе** → on-use; для библиотечных — `@stdlib/<h>`.
- **Типы-обёртки (`trusted-cpp`, `trusted-cpp-sync`, `resource`) — в `stdlib/core`;**
  заголовки встроенных типов — рядом со своими `.src`. Раскладка/исключения — Decisions ниже.

- **⚠ `trust/sequence_access.hpp` — единый ПРОВЕРЯЕМЫЙ доступ по индексу:** правило границ — ОДИН
  `trust::checkedIndex(index, size)` (отрицательный — от конца, выход — `std::out_of_range`); его
  используют `trust::seq_at(seq, i)` и view-типы (`std::span`; строковый — `std::string_view`). `seq_at`-`constexpr`
  (compile-time индексация из `@[comptime@]`); кодоген `[]` для built-in Array/строка эмитит его из привязки
  `kFreeFunction` (рантайм-символ `kSeqAt`).
- **⚠ `trust::seq_slice(seq, start, stop)` + `std::span<const Elem>` — view-срез Array/строка:**
  представление (указатель+длина), НЕ владеет буфером (Rust `&v[a..b]`/Go `s[a:b]`). Срез `a[i..j]`
  даёт тип `std::span<Elem^>` (C++-ABI `std::span<const Elem>`; C++20; `const Elem` — конст-аргумент шаблона),
  элемент — через `[]`/`seq_at`; мутабельный `std::span<Elem>` строится явно и допускает запись.
  Время жизни view НЕ отслеживается `@[dependent@]` (документированное ограничение: как C++ `string_view`).

- **⚠ Печать языкового типа — ADL-точка `printData` (единый вход `trust::printArg`, `trust/print_arg.hpp`):**
  `printArg` (constrained-перегрузка по концепту `HasPrintData` = наличие ADL `printData(value)`) отдаёт
  текстовую форму языкового типа и проходит прочие типы НЕИЗМЕННО (их печатает существующий `std::formatter`).
  Поэтому нативные типы (строка/Tensor/BigInteger/Rational/Range/Dict/Any/Nominal) НЕ должны объявлять
  `printData` — иначе печать начнёт брать его вместо собственного форматтера. ЕДИНСТВЕННЫЕ ADL-поставщики —
  hidden friend базисов `trust::Enum`/`trust::Variant` (находится ТОЛЬКО по ADL через базовый класс, поэтому
  структура производного типа НЕ меняется; инстанцируется лениво): имя активного члена из состава типа
  (`kMembers[ordinal]`/`kMemberNames[index()]`). record НЕ даёт `printData` — кодоген рендерит его ИНЛАЙН в
  точке печати (публичные поля по статической рефлексии; приватные → `_`); контейнер записей — тем же
  инлайн-рендером (см. `transpiler/emit/MEMORY.md`).
  **⚠ Контейнеры (`std::array`/`std::vector`/`std::optional`) рендерятся РЕКУРСИВНО тем же входом**
  (overload-ы `printArg`, отдают строку `[a, b]`/`_`), НЕ нативным range-форматтером (тот требует
  `std::formatter<элемент>`, которого для языкового элемента нет). `trust::printText(v)` — единая точка
  «значение → строка» (её зовёт запись-рендер полей и контейнерный рендер). FAIL-CLOSED:
  непечатаемая форма (ни `printData`, ни форматтер) даёт явную диагностику компилятора в точке
  `std::format` (единый владелец предиката печатаемости — система типов C++/формат; рукописного перечня нет).

- **⚠ `trust/format_runtime.hpp` — рантайм-примитивы форматирования:** `formatPrintf(fmt, args...)` —
  printf-семантика через `snprintf` с проверкой типов (несоответствие спецификатора/типа — `std::runtime_error`;
  избыток аргументов допустим; `%n` запрещён); `formatDynamic(fmt, args...)` (C++20) — динамическая
  runtime-строка `std::format` (разбор индексов, `std::vformat`, несовместимый тип/индекс — `std::format_error`).
  Символы `kFormatPrintf`/`kFormatDynamic`: языковая идентичность (`RuntimeSymbolId`, `DeclId`) — в
  `analysis/builtin_catalog.hpp`, целевые C++-имя/заголовок — в `target/runtime_symbols.hpp`; заголовок
  подключается on-use. Целевая функция `std::format` — синтетическое объявление `CallableOverload`
  (`builtinStdFormatDeclId`), а не runtime-символ. Ожидание printf-конверсии — типизированный `PExpect` (X-macro таблица; текст —
  производная для диагностики), сопоставление — `kindMatchesExpect` по enum.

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
