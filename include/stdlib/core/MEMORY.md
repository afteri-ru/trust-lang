# MEMORY.md

> scope: include/stdlib/core
> role: persistent-memory
> last_reviewed: 2026-12-29
> review_period: 30

## Architecture

Стандартная библиотека — СУЩНОСТИ на механизмах языка: `.src` на TrustLang + C++-заголовки: единый пакет
`share/trust/stdlib.trust`. Распаковка — `<build>/stdlib`; `build.conf` даёт `-Istdlib -Istdlib/include`.
Реализации builtin и библиотечные классы грузятся ЯВНО: зонтичный `std.src` (`\\std();`) грузит
`builtin/*.src`, `stdcpp`-реализации строк/памяти/string_view/контейнеров и модуль `tensor` (реализация built-in типа `Tensor`);
блок `\\std { ... }` реэкспортирует видимые импортёру `stdcpp/span`, `iterator`, `async`, `thread`, `cctype`, `ordered_map`; `dsl.src` — отдельно (`loadDslMacros`). Детали
реализаций builtin — `builtin/MEMORY.md`, async-слой — `async/MEMORY.md`.

## Facts and invariants

- **Stdlib — НЕ категория типов:** реализации предобъявленных builtin (`stdlib/builtin/*.src`) используют
  `=` (НЕ создают тип; `::=` создаёт новый); критерий встроенности — `types`. Одна реализация на
  `TypeId`; повтор — `-Wbuiltin-override`. Provider-gate — `pipeline` до HIR.
- **⚠ C++ floor стандартной библиотеки — c++17:** агрегированный пакет `\\std();` безусловно тянет
  базовые рантайм-заголовки (`builtin/rational`, `big_integer.hpp`), требующие
  c++17; поэтому типы `BigInteger`/`Rational` объявляют `@[cpp_std("c++17")@]` (их C++-носители
  невыразимы ниже — проверка ON-USE семантикой, fail-closed `SemanticCppStandardTooLow` вместо сырого `make`).
  Минимальная программа БЕЗ `\\std()` (без Dict/Any/args) собирается под c++11 — её floor определяется
  фактически включёнными заголовками (`trust/runtime_help.hpp`), а не объявлением.
- **⚠ Реализации builtin и библиотечные классы подключаются ЯВНО:** `\\std();`; `--stdlib` = корень stdlib
  в путях ПОИСКА модулей, `--no-stdlib` его убирает. Prelude-загрузки реализаций нет.
- **⚠ Префиксы НЕ смешиваются:** `@trust/…` — рантайм-примитивы; `@stdlib/…` — стандартная библиотека;
  оба — из `stdlib.trust` через `-Istdlib/include`.
- **⚠ Типы-обёртки `trusted-cpp`/`trusted-cpp-sync`/`resource` живут ЗДЕСЬ**
  (`include/stdlib/core/*.hpp`), публикуются `@stdlib/<h>.hpp`.
- **⚠ Владение — стандартные типы C++:** `shared<T>` → `std::shared_ptr<T>`, `weak<T>` → `std::weak_ptr<T>`,`unique<T[,D]>` → `std::unique_ptr<T[,D]>`; guarded-варианты — `trust::AccessShared`/`trust::Weak<AccessShared>` (`trusted-cpp-sync.hpp`). Собственных классов-обёрток для std-видов нет; `trusted-cpp.hpp` держит только хелперы (`checked_deref`, `Locker`, `lock/lock_const`, `weak_upgrade`, `to_shared/to_unique`, `ref_from_*`/`OwnerFactory`, `shared_downcast`/`shared_upcast`/`weak_downcast`, `adopt`, `has_value`).
- **⚠ Утилита `allocate_shared(a, value)` — C++-паритет `std::allocate_shared`:** модуль `mem_alloc.src` (загружается ЯВНО `\\mem_alloc();`, НЕ через `\\std();` — возврат `shared` тянет `trusted-cpp.hpp`, что нарушило бы provider-gate минимальных c++11-программ) → `std::allocate_shared<V>(a, value)` (одна аллокация: объект+control block); `AccessShared::from_emplace_with_alloc`. Аллокатор — аргумент создания, НЕ часть типа ссылки; пользовательская аллокация ресурса — `@[deleter]`+`adopt`.
- **⚠ Handle-API `shared`/`weak` объявлен в `mem.src` на маркерах `SharedHandle`/`WeakHandle`:** единый предикат `has_value` и `reset`. Кодоген отображает `has_value` на свободный `trust::has_value(x)` (перегрузки для std/guarded; без ветвления по виду ссылки), `reset` — нативный `.reset()`. `Weak::lock()` выровнен со `std::weak_ptr::lock()` (истёкшая → пустой результат); исключение формируется в точке захвата (`trust::lock(Weak<T>)`/`lock_const` — внешняя проверка пустоты, как для `shared`). `trusted_cpp_error` (`trusted-cpp.hpp`) бросает `std::runtime_error`.
- **⚠ Фабрики значения→владение — свободные хелперы `trusted-cpp.hpp`:** единый словарь по ПОЛНОМУ
  типу-владельцу — `trust::ref_from_value<Owner>`/`ref_from_emplace<Owner>`/`ref_from_emplace_as<Owner, Actual>`
  через `OwnerFactory<Owner>` (специализации для `std::shared_ptr`/`std::unique_ptr` здесь, для `AccessShared` —
  `trusted-cpp-sync.hpp`; производный тип сохраняется без слайсинга); касты `shared_downcast`/`shared_upcast`/
  `weak_downcast`; `trust::shared_adopt<V>`/`unique_adopt<T,D>`; статические фабрики `AccessShared::from_*`
  (включая `from_emplace_with_alloc`) — реализации-делегаты `OwnerFactory`. Таймаут-конструктор
  `AccessShared(value, timeout)` сохранён.
- **⚠ `@[enable_shared_from_this@]` — `std::enable_shared_from_this<C>`:** интринсики `shared_from_this()`/`weak_from_this()` (последний требует C++17); `AccessShared` control block `std::shared_ptr` не создаёт — `shared_from_this()` на синхронизированной ссылке бросает `std::bad_weak_ptr` (fail-closed, `std::enable_shared_from_this`).
- **⚠ `atomic<T>`/`IntrusivePtr<T>` — отдельные библиотечные модули:** `atomic.src` (`\\atomic();`) объявляет `<T> atomic ::- %std::atomic<T>` в `std:: {}` (каноническое имя; `:Atomic`/`:atomic` — вторые имена; `atomic<shared<T>>` → `std::atomic<std::shared_ptr<T>>`, C++20; `atomic<unique/weak/AccessShared>` — диагностика `SemanticAtomicPointeeUnsupported`); `intrusive.src` (`\\intrusive();`) + `intrusive.hpp`: `IntrusiveBase` (атомарный счётчик), `IntrusivePtr<T>` (strong-only; проверяемое `*`, `detach/reset/swap/use_count`, `downcast/upcast`, `std::hash`, free `swap`), `make_intrusive`/`intrusive_from_raw`. Оба грузятся ЯВНО (не через `\\std();`). `IntrusivePtr` несёт `@[ref_contract(intrusive)@]` (единый контракт ссылки, `types/type/reference_contract.hpp`) — участвует в анализе сильных циклов (`RefCycleHook`).
- **⚠ Синхронизированная ссылка — ОДИН замок на объект (ковариантность):** `trust::AccessShared<V,Policy,Impl>`
  хранит `shared_ptr<detail::AccessCell<Lock>>` (общий control, НЕ зависит от `V`) + типизированный view на
  значение внутри `detail::AccessBox` (значение и замок — в ОДНОЙ аллокации, один refcount). Ковариантный
  upcast `AccessShared<D,..>`→`AccessShared<B,..>` сохраняет control block ⇒ ОДИН замок при СОВПАДЕНИИ
  эффективного `Lock` (`Impl` иначе `Policy`); механизм задаёт 3-й параметр `Impl`, политика — семантический тег ([fact.owner]).
- **⚠ Рантайм-типы реализуются корневыми модулями `mem`/`stdcpp/exception`:** `\\mem();` —
  Access*/AccessShared/FreeDeleter/FileDeleter; `\\stdcpp\\exception();` — встроенный `std::exception`
  (каноническое C++-имя, реализация-алиас; `Exception`/`exception` — алиасы; грузит `\\std();`).
  Производные std-исключения — `stdcpp/stdexcept.src` (`\\stdcpp\\stdexcept();`).
  Кодоген-инъектируемые типы (ref-виды, `try`) требуют их явной загрузки.
- **⚠ Импорт нативного класса — оператор алиаса `::-`:** `Name ::- %std::name { ... }` регистрирует
  нативный класс с сохранением C++ ABI; `Name ::= %... { }` создаёт НОВЫЙ номинальный класс и даёт
  предупреждение `-Wnative-import-alias` («use '::- ' …»). Нативные классы stdcpp-модулей и stdlib
  (`thread`/`async`/`iterator`/`span`) объявляются через `::-`; реализации встроенных шаблонов — через `=`.
- **⚠ Нативные ШАБЛОНЫ C++ (`stdcpp/*`) — единый template-путь:** `<K <~ :IComparable, V> map ::- %std::map<K,V,Compare,Alloc>`
  (C++-имя/include и типовые параметры — из `.src`, [target.facts-owner]); вывод аргументов и кодоген — общие с builtin
  native-шаблонами (`getOrCreateNativeTemplateType`/`renderNativeTemplate`).
  **⚠ Параметры контейнеров зеркалят C++ ([naming.generic-vs-concrete]):** у `vector`/`deque`/`list`/`forward_list` — `Alloc = :std::allocator<...>`;
  у `map`/`set`/`unordered_*` — промежуточные функторы (`Compare`/`Hash`/`KeyEq`) с дефолтами из
  `stdcpp/functional.src` (`std::less`/`std::hash`/`std::equal_to`) + `Alloc`; адаптеры (`stack`/`queue`/`priority_queue`) —
  параметр контейнера. Дефолты заполняет ЕДИНАЯ точка инстанциации (опускаются только ХВОСТОВЫЕ — как в C++).
  Значение узла `std::map`/`unordered_map` — `std::pair<const K,V>` через конст-аргумент шаблона (`:value_type ::- :std::pair<:K^,:V>`, дефолт `Alloc = std::allocator<std::pair<const K,V>>`); helper `MapValue` удалён.
  **⚠ Ограничения КЛЮЧА контейнеров:** `map`/`multimap`/`set`/`multiset` → `:IComparable` (C++ `std::less<K>`);
  `unordered_*` → конъюнкция `(:IEquatable, :IHashable)` (C++ требует И `==`, И `std::hash<K>`); `:IComparable`/
  `:IEquatable` — системные интерфейсы-core, `:IHashable` — владелец `stdcpp/functional.src` (метод `hash`,
  capability-член [type-param.bound-single-clause]; функтор-аргумент `Compare`/`Hash`/`KeyEq` с `operator()` снимает bound-проверку ключа).
  Проверяются `boundViolationReason` в точке инстанциации (fail-closed; не-хешируемый/несравнимый ключ —
  ошибка АНАЛИЗАТОРА, не невалидный C++). C++-проекция — `static_assert` на ФАКТИЧЕСКИЙ функтор
  (`is_hash_invocable`/`is_less_invocable`/`is_eq_invocable`) либо `is_hashable`/`is_less_comparable`/
  `is_equality_comparable` без functor-параметра в `type_include_collector`; native-шаблоны-предикаты
  влиты в `stdcpp/functional.src` (реализация — `@trust/type_capabilities.hpp`).
- **⚠ `OrderedMap<K,V>` (`builtin/ordered_map`):** владеющий контейнер с СОХРАНЕНИЕМ порядка вставки
  (`trust::OrderedMap<K,V>`: `std::vector<pair<K,V>>` + индекс `std::unordered_map<K,size_t>`);
  доступ `k` (O(1)), `at` при промахе — `std::out_of_range`; `m[k]` — объявленный оператор
  индексации `_getitem_(k: K): V := %at ...;` → проверяемое чтение `(m).at(k)` ПО ЗНАЧЕНИЮ,
  `m[k] = v` — объявляемый оператор ЗАПИСИ `_setitem_(k: K, v: V): Void := %put ...;` →
  insert-on-write `(m).put(k, v)` (БЕЗ возврата ссылки во внутреннее хранилище); `keys()`/`values()`/`sort_keys()`
  возвращают `std::vector`. Контейнер РЕЭКСПОРТИРУЕТСЯ из зонтичного блока `\\std { … }` (а не из
  top-level `std.src`) — нативные generic-классы становятся видимы импортёру только оттуда.
  Ключ использует `std::hash`/`operator==` (строки/целые); ключ-ЗАПИСЬ требует специализации
  `std::hash`. Модуль грузится `\\std();`.
- **⚠ Производные C++ исключения импортируются слоем stdcpp, не target-фактами:** `stdcpp/stdexcept.src`
  (`\\stdcpp\\stdexcept()`, namespace `std::`) объявляет `runtime_error`/`logic_error`/`invalid_argument`/
  `out_of_range`/... как НАТИВНЫЕ классы (`%std::...`) С ОБЪЯВЛЕННОЙ C++-ИЕРАРХИЕЙ (базы в `.src`, `::-` принимает список trust-баз); `.what()` объявлен ОДИН раз на `std::exception` и наследуется производными (дублей нет); база `std::exception` —
  встроенный тип из `stdcpp/exception.src` (каноническое имя; алиасы `Exception`/`exception`); обработка ошибок C/C++ — `stdcpp/system_error.src`
  (модуль `stdcpp/system_error`: `system_error` даёт `what()`/`code()`, `error_code` — `value()`/`message()`).
  `TypeCppFacts` остаётся только внутренними сид-фактами. Многоуровневый `catch`
  диспетчеризуется самим C++ (`<stdexcept>`/`<system_error>`) по фактическому типу: ветви производных — раньше базовой. Объявленная иерархия видна статически (`isSubtypeOf` обходит объявленные базы; `std::out_of_range <: std::logic_error <: std::exception`).
- **⚠ Re-throw нативного исключения — `%|%` (DSL `throw;`):** внутри ветви `catch` эмитит C++ `throw;`
  (повторный бросок ТЕКУЩЕГО исключения как есть), чтобы внешний `catch(<base>&)` поймал его в исходном типе;
  вне `catch` — ошибка кодогена (нет активного исключения). Владелец — `transpiler/emit` (`visit_ThrowStmt`,
  `m_catchDepth`, `JumpStmt::m_rethrow`).
- **⚠ Встроенный базовый тип исключения — `std::exception` (каноническое C++-имя, Group `kExceptions`):**
  как `std::basic_string` у строк: identity в `types`, реализация-алиас C++ (`stdcpp/exception.src`,
  `exception = %std::exception { what }`, алиасы `:Exception`/`:exception`); отдельного `trust::Error` нет.
  DSL `throw(e)` ≡ `%| e |%`. Оператор `visit_ThrowStmt` эмитит `throw x`: тип операнда ОБЯЗАН быть
  исключением (`:std::exception` или наследник — объявленная база/native), бросается КАК ЕСТЬ
  (fail-closed иначе, `ThrowNotException`); пустая неименованная передача `%| _ |%` — ошибка `EmptyThrow`
  (нет C++-аналога; проброс — `%|%`). `@assert` — фатально (не ловится), `throw` — ловимо.
- **⚠ Ошибки рантайма — стандартные C++ исключения по категории (кодоген и stdlib):**
  границы/ключ контейнера → `std::out_of_range` (`std::vector` insert/erase, `seq_at`, `Dict`, `Range::at`,
  `OrderedMap::at`); переполнение знаковой арифметики → `std::overflow_error`; деление/остаток/знаменатель
  на ноль → `std::domain_error`; неудачный каст (`~>`/`~~>`/Any) → `std::bad_cast` (`stdcpp/typeinfo.src`);
  недостижимая ветка runtime-dispatch → `std::logic_error`; `checked_cast` вне диапазона → `std::range_error`;
  null-deref/ошибки форматирования/потоки → `std::runtime_error`. std-протокольные
  `std::bad_alloc`/`bad_any_cast`/`format_error` остаются std.
- **Заменяемые реализации:** дефолт — `\\std();` (`builtin/rational.src`); альтернатива —
  `stdlib/builtin/rational_openssl.src` явным модулем ВМЕСТО `\\std();`.
- **⚠ `:Tensor` — Core-тип:** предобъявлен в `types`, реализация — модуль `tensor` ЭТОГО пакета
  (`\\std();`). Элементный доступ `t[i]`/`t[i,j,…]` — через
  ОБЪЯВЛЕННЫЙ `_getitem_(i:Int64, ...):TemplateParam` (bounds-check, единый оператор); срез `t[a..b]` — полуоткрытый `[a,b)`,
  расширенный индекс `t[..., i]`/`t[_, i]` (`...` — остальные оси, `_` — новая ось) — всё через ЕДИНЫЙ `[]`-вход
  (`AccessResolver::resolveSubscriptOperatorAccess`; разбор осей — общий `expandTensorIndex`, кэшем `select`/`unsqueeze`).
  `:SparseTensor` — отдельный Core-тип с общим C++-представлением `trust::Tensor<Elem>` (COO-хранение, `toSparse/toDense`).
  Арифметика `+ - * /`, сравнения `== != < <= > >=` (поэлементный `Tensor<Bool>`), логика `&&`/`||` (Bool-тензоры),
  broadcast статических форм; методы `sum/matmul/reshape/transpose/flatten/squeeze/unsqueeze/abs/neg/exp/log/sqrt/max/min/mean/toSparse/toDense`.
- **⚠ Тензор — контракт линковки `trust_tensor`:** `@[link("trust_tensor")@]`/`[[link.headers]] stdlib/tensor.hpp`
  → always-built loader `libtrust_tensor.so`; torch живёт ТОЛЬКО в сменных провайдер-плагинах
  `libtrust-tensor-torch-<variant>-<abi>.so` (dlopen, runtime-зависимость). Тензорные заголовки — `tensor.hpp`,
  `tensor_runtime.hpp` (в `include/stdlib/`).
- **⚠ Инициализация/обратные конверсии `Tensor` — единый владелец `types/tensor_source.hpp`**
  (`tensorSourceKindOf`/`tensorReverseKindOf`): строка→коды символов, Dict→форма (recursive), Range→последовательность (`fromRange`), обратно rank-1→строка
  и shape→Dict; статическая проверка формы/литерала — `semantic/typer/tensor_source_check.hpp`; заполнение
  `...` — общий `ellipsis.cpp`. Выбор устройства/бэкенда (`auto`) — владелец loader (см. `runtime/MEMORY.md`).
- **⚠ `@[dependent@]` на КЛАССЕ наследуется производными типами** (`Box<Int32>`) — методы не помечать.
- **⚠ Контейнеры-шаблоны несут `@[container@]`** (`std::vector`/`std::array`/`std::optional`/`Range`/`std::basic_string`, `:-` std-контейнеры);
  их элементы — типовые аргументы инстанса (не `value_type`). Метод безусловного удаления элементов
  (`.clear()`) несёт `@[releases@]` — снимает зависимость получателя; `pop_back`/`erase` не помечаются.
- **⚠ Итератор — ЕДИНЫЙ шаблон `Iterator<T, Cap, Dir>` без обёрток-подвидов:** один `.src`-шаблон с полным
  списком методов над ОДНИМ C++-курсором `%trust::IteratorCore<T, Cap, Dir>` (`iterator.hpp`). Вид задаётся
  ПАРАМЕТРАМИ шаблона (входят в identity): `Cap` — способность (0 forward-only, 1 bidirectional, 2 random-access),
  `Dir` — направление (0 прямой `begin/end`, 1 обратный `rbegin/rend`). Модуль `iterator`, зонтичный `\std();`,
  `@[dependent@]` на шаблоне. C++-методы std-итераторов НЕ импортируются (печатается как
  `trust::IteratorCore<T, Cap, Dir>`; внутренности скрыты). Все методы (`*`, `++`, `--`, `at`, `advance`) объявлены
  один раз на шаблоне; Cap/Dir — разные типы (прямой≠обратный, разная способность — ошибка присваивания);
  проверки границ/`--` на forward-only — fail-closed `std::runtime_error` (C++ `retreat`/`at`/`advance`).
  **Создание — ТОЛЬКО конструктор от ОДНОГО объекта** (`Iterator<Int32, 2, 0>(v)` / `Iterator<Int32, 2, 1>(v)`);
  парный `(first,last)`-конструктор приватный (недостижим из TrustLang) → «итератор из двух объектов» невыразим.
  Элемент выводится CTAD из `value_type`; Cap/Dir — из типа-цели или дефолтны. Завершённость — `while(it)` через C++
  `explicit operator bool` (метода `hasNext` НЕТ; `!it`/`!!it` требуют `Bool`, для нативных видов не заведено).
  База C++11: `std::begin/end`/`rbegin/rend`, `iterator_traits`, tag-dispatch. Корутины — `SyncGenerator`/`AsyncGenerator`
  (`async/MEMORY.md`). Async-слой (`trust::async`): `#include`/`-pthread` ON-USE по `[[link.headers]]`.
- **⚠ Нативные шаблоны копируются только при ТОЧНОЙ идентичности:** `checkAssignmentNarrowing` для
  value-типов нативных шаблонов требует `sc == dc` (разные шаблоны/аргументы — `SemanticCannotAssignNative`).
  Поэтому `Iterator<Int32,0,0> = Iterator<Int32,1,1>` и `std::vector = std::list` — ошибка анализатора, а не
  отложенный сбой C++ (иначе курсоры разных Cap/Dir смешивались бы).
- **⚠ Алгоритмы над `std::vector` (модуль `algorithm`, грузится `\\std();`):** свободные generic-функции
  `sort`/`sort_by`/`reverse`/`unique`/`contains`/`index_of`/`find` (тела — EMBED на
  `std::stable_sort`/`std::reverse`/`std::unique` над владеющим `std::vector`; поиск — проверяемый доступ);
  обход — конструктор `Iterator<Int32, 2, 0>(v)` / `Iterator<Int32, 2, 1>(v)` (единый шаблон
  `Iterator`, без второго механизма — [fact.owner]/§4). Стабильная
  сортировка — детерминизм ([determinism.reproducibility]).
- **⚠ `std::array` — абстрактный native-ШАБЛОН `<Elem,N> array = %std::array<Elem,N>`** (как `std::vector`):
  инстанс `std::array<:Elem,N>` — ЕДИНЫЙ `getOrCreateNativeTemplateType`, identity — `NativeTemplateTag`+args
  (размерность — value-узел). Роста/итератора
  `std::array` НЕ имеет: обход — только индексом `a[i]` (проверяемый `trust::seq_at`); `begin`/алгоритмы над
  `std::array` не предоставляются.
- **⚠ ПОТОКИ POSIX:** модуль `thread.src` (`ThreadJob`, `ThreadAttributes`, `PThread`) + заголовок
  `thread.hpp`; контракт `@[thread@]`/`@[thread_safe@]` и эффекты тела — владелец
  `semantic/ref/thread_check`; `-pthread` приходит с загруженным stdlib.
- **⚠ Исполнитель корутин `AsyncPool` — на `std::execution` (stdexec):** движок (собственно
  `exec::static_thread_pool` + возобновление корутины) СКОМПИЛИРОВАН в `trust-runtime`
  (`src/runtime/thread_pool_engine.cpp`), а поставляемый `async/thread_pool.hpp` НЕ содержит stdexec —
  поэтому товарные программы не компилируют stdexec и emitted build-каталоги не растут. `[[link.headers]]`
  `thread_pool.hpp` → `trust-runtime` + `pthread`. Единый путь исполнения async-воркеров; pthread-примитивы
  (`thread.hpp`) остаются фундаментом.

- **⚠ `std::vector` C++11-совместимость:** `vector.src` объявляет `@[cpp_std("c++11")@]` и подключает только `trust/vector_support.hpp` (а не C++17-зависимый `container_support.hpp`); `vecInsert`/`vecErase` проверяют границы и всегда бросают `std::out_of_range` (C++11-совместимо; C++17-зависимый `trust/error.hpp` больше не тянется).
- **⚠ C++11-fallback `std::optional`/`std::expected`:** модель `stdcpp/{optional,expected}.src` переключает C++-представление по `@_TARGET_CPP_STANDARD_` (`@_OPTION_SWITCH_`): C++11..14/20 → `trust::Optional`/`trust::Expected` (companion `builtin/{optional,expected}.hpp`), иначе `std::optional`/`std::expected`; `trust::checked_cast.hpp` переписан на C++11. `stdcpp/{bitset,valarray}.src` — канонические `std::bitset<N>`/`std::valarray<T>`. Exceptions `bad_optional_access`/`bad_expected_access<E>` — то же переключение. Та же схема для `std::string_view` (`trust::StringView`), `std::span` (`trust::Span`), `std::format`/`std::format_error` (`trust::format`/`trust::FormatError`; поля `{}`/`{N}`, спец-формат fail-closed), `std::filesystem` (`trust::Path`/`trust::FilesystemError`/`trust::fs*`, POSIX); литеральный формат-вызов идёт в `trust::format` под <c++20, `formatDynamic`/`@print` остаются C++20. Прямые std-классы (C++11+): `std::ratio` (`ratio.src`), `std::numeric_limits<T>` (`limits.src`), `std::chrono::duration` (`chrono.src`), `std::exception_ptr`/`current_exception`/`rethrow_exception` (`exception.src`), `std::reference_wrapper`/`ref`/`cref` (`functional.src`).

- **⚠ `@[static_view@]` → capability `TypeStore::isStaticViewType`:** `std::span`/`std::string_view` распознаются АВТОМАТИЧЕСКИ по структуре объявления (`@[dependent@]` + const `.size^(): UInt64` + const `.data^(): ptr const Elem^`); ручной атрибут проверяется тем же предикатом (явная ошибка `SemanticStaticViewRequires`). Target-directed конверсии литерала и fix-it проверяют capability, не имя класса.

## Decisions

- Раскладку архива описывает сам манифест `trust.toml`; система сборки передаёт только каталог пакета
  и путь архива.
- **⚠ Потоки: примитивы — pthread; воркеры — `std::execution` (stdexec):** исполнитель корутин
  (`AsyncPool`) реализован на C++26 `std::execution` (scheduler/sender, референсная реализация
  NVIDIA/stdexec); движок скомпилирован в `trust-runtime`, поставляемый заголовок — без stdexec.
  Языковой контракт `@[thread@]` не меняется.

## Relations

- `runtime`, `types`, `package`, `trust`, `semantic/ref`; детали — `builtin/MEMORY.md`, `async/MEMORY.md`.
