# MEMORY.md

> scope: include/stdlib/core
> role: persistent-memory
> last_reviewed: 2026-12-05
> review_period: 30

## Architecture

Стандартная библиотека — СУЩНОСТИ на механизмах языка: `.src` на TrustLang + C++-заголовки: единый пакет
`share/trust/stdlib.trust`. Распаковка — `<build>/stdlib`; `build.conf` даёт `-Istdlib -Istdlib/include`.
Реализации builtin и библиотечные классы грузятся ЯВНО: зонтичный `std.src` (`\std();`) грузит
`builtin/*.src`, модуль `tensor` (реализация built-in типа `Tensor`) и реэкспортирует `iterator`/`async`; `dsl.src` — отдельно (`loadDslMacros`). Детали
реализаций builtin — `builtin/MEMORY.md`, async-слой — `async/MEMORY.md`.

## Facts and invariants

- **Stdlib — НЕ категория типов:** реализации предобъявленных builtin (`stdlib/builtin/*.src`) используют
  `=` (НЕ создают тип; `::=` создаёт новый); критерий встроенности — `types`. Одна реализация на
  `TypeId`; повтор — `-Wbuiltin-override`. Provider-gate — `pipeline` до HIR.
- **⚠ Реализации builtin и библиотечные классы подключаются ЯВНО:** `\std();`; `--stdlib` = корень stdlib
  в путях ПОИСКА модулей, `--no-stdlib` его убирает. Prelude-загрузки реализаций нет.
- **⚠ Префиксы НЕ смешиваются:** `@trust/…` — рантайм-примитивы; `@stdlib/…` — стандартная библиотека;
  оба — из `stdlib.trust` через `-Istdlib/include`.
- **⚠ Типы-обёртки `trusted-cpp`/`trusted-cpp-sync`/`resource`/`outcomes` живут ЗДЕСЬ**
  (`include/stdlib/core/*.hpp`), публикуются `@stdlib/<h>.hpp`.
- **⚠ Рантайм-типы реализуются корневыми модулями `mem`/`exceptions`:** `\mem();` —
  Access*/AccessShared/StaticUnique/FreeDeleter/FileDeleter; `\exceptions();` — StdException +
  OutcomeAny/OutcomePlus/OutcomeMinus (оба грузит `\std();`). Кодоген-инъектируемые типы (ref-виды,
  `try`) требуют их явной загрузки.
- **⚠ Импорт нативного класса — оператор алиаса `::-`:** `Name ::- %std::name { ... }` регистрирует
  нативный класс с сохранением C++ ABI; `Name ::= %... { }` создаёт НОВЫЙ номинальный класс и даёт
  предупреждение `-Wnative-import-alias` («use '::- ' …»). Все stdcpp-модули и stdlib
  (`thread`/`async`/`iterator`/`sequence_view`) используют `::-` для нативных объявлений.
- **⚠ Производные C++ исключения импортируются слоем stdcpp, не target-фактами:** `stdcpp/stdexcept.src`
  (`\\stdcpp\\stdexcept()`, namespace `std::`) объявляет `runtime_error`/`logic_error`/`invalid_argument`/
  `out_of_range`/... как НАТИВНЫЕ классы (`%std::...`); база `std::exception` — `StdException` из
  `exceptions.src`. `TypeCppFacts` остаётся только внутренними сид-фактами. Многоуровневый `catch`
  диспетчеризуется самим C++ (`<stdexcept>`) по фактическому типу: ветви производных — раньше базовой.
- **⚠ Собственные ошибки C++-реализаций stdlib — `trust::OutcomeMinus`** (`: OutcomeAny`,
  `std::runtime_error`): ловится и TrustLang, и C++; std-протокольные `std::bad_alloc`/`bad_any_cast`/
  `format_error` остаются std.
- **Заменяемые реализации:** дефолт — `\std();` (`builtin/rational.src`); альтернатива —
  `stdlib/builtin/rational_openssl.src` явным модулем ВМЕСТО `\std();`.
- **⚠ `:Tensor` — Core-тип:** предобъявлен в `types`, реализация — модуль `tensor` ЭТОГО пакета
  (`\std();`; отдельного пакета `tensor` больше нет). Элементный доступ `t[i]`/`t[i,j,…]` — через
  ОБЪЯВЛЕННЫЙ `_getitem_(i:Int64, ...):TemplateParam` (bounds-check, единый оператор); срез `t[a..b]` — полуоткрытый `[a,b)`,
  расширенный индекс `t[..., i]`/`t[_, i]` (`...` — остальные оси, `_` — новая ось) — всё через ЕДИНЫЙ `[]`-вход
  (`AccessResolver::resolveSubscriptOperatorAccess`; разбор осей — общий `expandTensorIndex`, кэшем `select`/`unsqueeze`).
  `:SparseTensor` — отдельный Core-тип с общим C++-представлением `trust::Tensor<Elem>` (COO-хранение, `toSparse/toDense`).
  Арифметика `+ - * /`, сравнения `== != < <= > >=` (поэлементный `Tensor<Bool>`), логика `&&`/`||` (Bool-тензоры),
  broadcast статических форм; методы `sum/matmul/reshape/transpose/flatten/squeeze/unsqueeze/abs/neg/exp/log/sqrt/max/min/mean/toSparse/toDense`.
- **⚠ Тензор — контракт линковки `trust_tensor`:** `@[link("trust_tensor")]`/`[[link.headers]] stdlib/tensor.hpp`
  → always-built loader `libtrust_tensor.so`; torch живёт ТОЛЬКО в сменных backend-плагинах
  `libtrust_tensor_torch_<variant>.so` (dlopen, runtime-зависимость). Тензорные заголовки — `tensor.hpp`,
  `tensor_runtime.hpp` (в `include/stdlib/`).
- **⚠ Инициализация/обратные конверсии `Tensor` — единый владелец `types/tensor_source.hpp`**
  (`tensorSourceKindOf`/`tensorReverseKindOf`): Str→коды символов, Dict→форма (recursive), Range→последовательность (`fromRange`), обратно rank-1→Str
  и shape→Dict; статическая проверка формы/литерала — `semantic/typer/tensor_source_check.hpp`; заполнение
  `...` — общий `ellipsis.cpp`. Выбор устройства/бэкенда (`auto`) — владелец loader (см. `runtime/MEMORY.md`).
- **⚠ `@[dependent]` на КЛАССЕ наследуется производными типами** (`Iterator<T>`, `Box<Int32>`) — методы
  не помечать.
- **⚠ Итераторы:** `Iterator<T>` ↔ `trust::Iterator<T>`; корутинные источники — `SyncGenerator`/
  `AsyncGenerator` (`async/MEMORY.md`). Async-слой (`trust::async`): `#include`/`-pthread` ON-USE по
  `[[link.headers]]`.
- **⚠ ПОТОКИ POSIX:** модуль `thread.src` (`ThreadJob`, `ThreadAttributes`, `PThread`) + заголовок
  `thread.hpp`; контракт `@[thread]`/`@[thread_safe]` и эффекты тела — владелец
  `semantic/ref/thread_check`; `-pthread` приходит с загруженным stdlib.
- **⚠ Исполнитель корутин `AsyncPool` — на `std::execution` (stdexec):** движок (собственно
  `exec::static_thread_pool` + возобновление корутины) СКОМПИЛИРОВАН в `trust-runtime`
  (`src/runtime/thread_pool_engine.cpp`), а поставляемый `async/thread_pool.hpp` НЕ содержит stdexec —
  поэтому товарные программы не компилируют stdexec и emitted build-каталоги не растут. `[[link.headers]]`
  `thread_pool.hpp` → `trust-runtime` + `pthread`. Единый путь исполнения async-воркеров; pthread-примитивы
  (`thread.hpp`) остаются фундаментом.

## Decisions

- Раскладку архива описывает сам манифест `trust.toml`; система сборки передаёт только каталог пакета
  и путь архива.
- **⚠ Потоки: примитивы — pthread; воркеры — `std::execution` (stdexec):** исполнитель корутин
  (`AsyncPool`) реализован на C++26 `std::execution` (scheduler/sender, референсная реализация
  NVIDIA/stdexec); движок скомпилирован в `trust-runtime`, поставляемый заголовок — без stdexec.
  Языковой контракт `@[thread]` не меняется.

## Relations

- `runtime`, `types`, `package`, `trust`, `semantic/ref`; детали — `builtin/MEMORY.md`, `async/MEMORY.md`.
