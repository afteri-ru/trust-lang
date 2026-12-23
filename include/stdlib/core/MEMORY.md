# MEMORY.md

> scope: include/stdlib/core
> role: persistent-memory
> last_reviewed: 2026-12-21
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
- **⚠ C++ floor стандартной библиотеки — c++17:** агрегированный пакет `\std();` безусловно тянет
  базовые рантайм-заголовки (`trust/tuple.hpp` через `builtin/rational`, `big_integer.hpp`), требующие
  c++17; поэтому типы `BigInteger`/`Rational` объявляют `@[cpp_std("c++17")@]` (их C++-носители
  невыразимы ниже — проверка ON-USE семантикой, fail-closed `SemanticCppStandardTooLow` вместо сырого `make`).
  Минимальная программа БЕЗ `\std()` (без Dict/Any/args) собирается под c++11 — её floor определяется
  фактически включёнными заголовками (`trust/runtime_help.hpp`), а не объявлением.
- **⚠ Реализации builtin и библиотечные классы подключаются ЯВНО:** `\std();`; `--stdlib` = корень stdlib
  в путях ПОИСКА модулей, `--no-stdlib` его убирает. Prelude-загрузки реализаций нет.
- **⚠ Префиксы НЕ смешиваются:** `@trust/…` — рантайм-примитивы; `@stdlib/…` — стандартная библиотека;
  оба — из `stdlib.trust` через `-Istdlib/include`.
- **⚠ Типы-обёртки `trusted-cpp`/`trusted-cpp-sync`/`resource` живут ЗДЕСЬ**
  (`include/stdlib/core/*.hpp`), публикуются `@stdlib/<h>.hpp`.
- **⚠ Владение — стандартные типы C++:** `shared<T>` → `std::shared_ptr<T>`, `weak<T>` → `std::weak_ptr<T>`,`unique<T[,D]>` → `std::unique_ptr<T[,D]>`; guarded-варианты — `trust::AccessShared`/`trust::Weak<AccessShared>` (`trusted-cpp-sync.hpp`). Собственных классов-обёрток для std-видов нет; `trusted-cpp.hpp` держит только хелперы (`checked_deref`, `Locker`, `lock/lock_const`, `weak_upgrade`, `to_shared/to_unique`, `ref_from_*`/`OwnerFactory`, `shared_downcast`/`shared_upcast`/`weak_downcast`, `adopt`, `has_value`).
- **⚠ Утилита `allocate_shared(a, value)` — C++-паритет `std::allocate_shared`:** модуль `mem_alloc.src` (загружается ЯВНО `\mem_alloc();`, НЕ через `\std();` — возврат `shared` тянет `trusted-cpp.hpp`, что нарушило бы provider-gate минимальных c++11-программ) → `std::allocate_shared<V>(a, value)` (одна аллокация: объект+control block); `AccessShared::from_emplace_with_alloc`. Аллокатор — аргумент создания, НЕ часть типа ссылки; пользовательская аллокация ресурса — `@[deleter]`+`adopt`.
- **⚠ Handle-API `shared`/`weak` объявлен в `mem.src` на маркерах `SharedHandle`/`WeakHandle`:** единый предикат `has_value` и `reset`. Кодоген отображает `has_value` на свободный `trust::has_value(x)` (перегрузки для std/guarded; без ветвления по виду ссылки), `reset` — нативный `.reset()`. `Weak::lock()` выровнен со `std::weak_ptr::lock()` (истёкшая → пустой результат); исключение формируется в точке захвата (`trust::lock(Weak<T>)`/`lock_const` — внешняя проверка пустоты, как для `shared`). `trusted_cpp_error` (`trusted-cpp.hpp`) бросает `trust::Error` (наследник `std::runtime_error`).
- **⚠ Фабрики значения→владение — свободные хелперы `trusted-cpp.hpp`:** единый словарь по ПОЛНОМУ
  типу-владельцу — `trust::ref_from_value<Owner>`/`ref_from_emplace<Owner>`/`ref_from_emplace_as<Owner, Actual>`
  через `OwnerFactory<Owner>` (специализации для `std::shared_ptr`/`std::unique_ptr` здесь, для `AccessShared` —
  `trusted-cpp-sync.hpp`; производный тип сохраняется без слайсинга); касты `shared_downcast`/`shared_upcast`/
  `weak_downcast`; `trust::shared_adopt<V>`/`unique_adopt<T,D>`; статические фабрики `AccessShared::from_*`
  (включая `from_emplace_with_alloc`) — реализации-делегаты `OwnerFactory`. Таймаут-конструктор
  `AccessShared(value, timeout)` сохранён.
- **⚠ `@[enable_shared_from_this@]` — `std::enable_shared_from_this<C>`:** интринсики `shared_from_this()`/`weak_from_this()` (последний требует C++17); `AccessShared` control block `std::shared_ptr` не создаёт — `shared_from_this()` на синхронизированной ссылке бросает `trust::Error` (fail-closed).
- **⚠ `atomic<T>`/`IntrusivePtr<T>` — отдельные библиотечные модули:** `atomic.src` (`\atomic();`) объявляет `<T> Atomic ::- %std::atomic<T>` (`:atomic` алиас; `atomic<shared<T>>` → `std::atomic<std::shared_ptr<T>>`, C++20; `atomic<unique/weak/AccessShared>` — диагностика `SemanticAtomicPointeeUnsupported`); `intrusive.src` (`\intrusive();`) + `intrusive.hpp`: `IntrusiveBase` (атомарный счётчик), `IntrusivePtr<T>` (strong-only; проверяемое `*`, `detach/reset/swap/use_count`, `downcast/upcast`, `std::hash`, free `swap`), `make_intrusive`/`intrusive_from_raw`. Оба грузятся ЯВНО (не через `\std();`). `IntrusivePtr` несёт `@[ref_contract(intrusive)@]` (единый контракт ссылки, `types/type/reference_contract.hpp`) — участвует в анализе сильных циклов (`RefCycleHook`).
- **⚠ Синхронизированная ссылка — ОДИН замок на объект (ковариантность):** `trust::AccessShared<V,Policy,Impl>`
  хранит `shared_ptr<detail::AccessCell<Lock>>` (общий control, НЕ зависит от `V`) + типизированный view на
  значение внутри `detail::AccessBox` (значение и замок — в ОДНОЙ аллокации, один refcount). Ковариантный
  upcast `AccessShared<D,..>`→`AccessShared<B,..>` сохраняет control block ⇒ ОДИН замок при СОВПАДЕНИИ
  эффективного `Lock` (`Impl` иначе `Policy`); механизм задаёт 3-й параметр `Impl`, политика — семантический тег ([fact.owner]).
- **⚠ Рантайм-типы реализуются корневыми модулями `mem`/`exceptions`:** `\mem();` —
  Access*/AccessShared/FreeDeleter/FileDeleter; `\exceptions();` — база исключений
  (`Exception`, C++-алиас `std::exception`) + `Error` (типизированная база ошибок; оба грузит `\std();`).
  Кодоген-инъектируемые типы (ref-виды, `try`) требуют их явной загрузки.
- **⚠ Импорт нативного класса — оператор алиаса `::-`:** `Name ::- %std::name { ... }` регистрирует
  нативный класс с сохранением C++ ABI; `Name ::= %... { }` создаёт НОВЫЙ номинальный класс и даёт
  предупреждение `-Wnative-import-alias` («use '::- ' …»). Все stdcpp-модули и stdlib
  (`thread`/`async`/`iterator`/`sequence_view`) используют `::-` для нативных объявлений.
- **⚠ Нативные ШАБЛОНЫ C++ (`stdcpp/*`) — единый template-путь:** `<K <~ :IComparable, V> map ::- %std::map<K,V,Compare,Alloc>`
  (C++-имя/include и типовые параметры — из `.src`, [target.facts-owner]); вывод аргументов и кодоген — общие с builtin
  native-шаблонами (`getOrCreateNativeTemplateType`/`renderNativeTemplate`).
  **⚠ Параметры контейнеров зеркалят C++ ([naming.generic-vs-concrete]):** у `vector`/`deque`/`list`/`forward_list` — `Alloc = :allocator<...>`;
  у `map`/`set`/`unordered_*` — промежуточные функторы (`Compare`/`Hash`/`KeyEq`) с дефолтами из
  `stdcpp/functional.src` (`std::less`/`std::hash`/`std::equal_to`) + `Alloc`; адаптеры (`stack`/`queue`/`priority_queue`) —
  параметр контейнера. Дефолты заполняет ЕДИНАЯ точка инстанциации (опускаются только ХВОСТОВЫЕ — как в C++).
  Значение узла `std::map`/`unordered_map` (`std::pair<const K,V>`) даёт helper-alias `std::MapValue` (`%trust::MapValue`).
  **⚠ Ограничения КЛЮЧА контейнеров:** `map`/`multimap`/`set`/`multiset` → `:IComparable` (C++ `std::less<K>`);
  `unordered_*` → конъюнкция `(:IEquatable, :IHashable)` (C++ требует И `==`, И `std::hash<K>`); `:IComparable`/
  `:IEquatable` — системные интерфейсы-core, `:IHashable` — владелец `stdcpp/key_constraints.src` (метод `hash`,
  capability-член [type-param.bound-single-clause]; функтор-аргумент `Compare`/`Hash`/`KeyEq` с `operator()` снимает bound-проверку ключа).
  Проверяются `boundViolationReason` в точке инстанциации (fail-closed; не-хешируемый/несравнимый ключ —
  ошибка АНАЛИЗАТОРА, не невалидный C++). C++-проекция — `static_assert` на ФАКТИЧЕСКИЙ функтор
  (`is_hash_invocable`/`is_less_invocable`/`is_eq_invocable`) либо `is_hashable`/`is_less_comparable`/
  `is_equality_comparable` без functor-параметра в `type_include_collector`; native-шаблоны-предикаты
  объявлены в `stdcpp/type_capabilities.src` (реализация — `@trust/type_capabilities.hpp`).
- **⚠ `OrderedMap<K,V>` (`builtin/ordered_map`):** владеющий контейнер с СОХРАНЕНИЕМ порядка вставки
  (`trust::OrderedMap<K,V>`: `std::vector<pair<K,V>>` + индекс `std::unordered_map<K,size_t>`);
  доступ `k` (O(1)), `at` при промахе — `trust::Error`; `m[k]` — объявленный оператор
  индексации `_getitem_(k: K): V := %at ...;` → проверяемое чтение `(m).at(k)` ПО ЗНАЧЕНИЮ,
  `m[k] = v` — объявляемый оператор ЗАПИСИ `_setitem_(k: K, v: V): Void := %put ...;` →
  insert-on-write `(m).put(k, v)` (БЕЗ возврата ссылки во внутреннее хранилище); `keys()`/`values()`/`sort_keys()`
  возвращают `Vector`. Контейнер РЕЭКСПОРТИРУЕТСЯ из зонтичного блока `\std { … }` (а не из
  top-level `std.src`) — нативные generic-классы становятся видимы импортёру только оттуда.
  Ключ использует `std::hash`/`operator==` (строки/целые); ключ-ЗАПИСЬ требует специализации
  `std::hash`. Модуль грузится `\std();`.
- **⚠ Производные C++ исключения импортируются слоем stdcpp, не target-фактами:** `stdcpp/stdexcept.src`
  (`\\stdcpp\\stdexcept()`, namespace `std::`) объявляет `runtime_error`/`logic_error`/`invalid_argument`/
  `out_of_range`/... как НАТИВНЫЕ классы (`%std::...`) с методом `.what()`; база `std::exception` —
  `Exception` (trust-имя БЕЗ namespace, C++-алиас `:std::exception`) из `exceptions.src` (тоже `.what()`); обработка ошибок C/C++ — `stdcpp/system_error.src`
  (модуль `stdcpp/system_error`: `system_error` даёт `what()`/`code()`, `error_code` — `value()`/`message()`).
  `TypeCppFacts` остаётся только внутренними сид-фактами. Многоуровневый `catch`
  диспетчеризуется самим C++ (`<stdexcept>`/`<system_error>`) по фактическому типу: ветви производных — раньше базовой.
- **⚠ Re-throw нативного исключения — `%|%` (DSL `throw;`):** внутри ветви `catch` эмитит C++ `throw;`
  (повторный бросок ТЕКУЩЕГО исключения как есть), чтобы внешний `catch(<base>&)` поймал его в исходном типе;
  вне `catch` — ошибка кодогена (нет активного исключения). Владелец — `transpiler/emit` (`visit_ThrowStmt`,
  `m_catchDepth`, `JumpStmt::m_rethrow`).
- **⚠ `Error` — встроенный базовый тип ошибки (Group `kExceptions`), `= %trust::Error` (`exceptions.src`):**
  `trust::Error : std::runtime_error` (методы `what()`/`message()`/`code()`; C++-тело — `trust/error.hpp`,
  `@stdlib/error.hpp` включает его). DSL
  `throw(e)` ≡ `%| e |%`. Оператор `visit_ThrowStmt` эмитит `throw x`: тип операнда ОБЯЗАН быть исключением
  (`:Error`/`:std::exception` или наследник), бросается КАК ЕСТЬ (fail-closed иначе, `ThrowNotException`);
  пустая неименованная передача `%| _ |%` — ошибка `EmptyThrow` (нет C++-аналога; проброс — `%|%`).
  Поэтому `catch(e:Error)` даёт `.message()`/`.code()`, а `catch(:std::exception)` ловит `Error` по подтипу
  (C++-inheritance). `@assert` — фатально (не ловится), `throw` — ловимо.
- **⚠ Собственные ошибки C++-реализаций stdlib — `trust::Error`** (`: std::runtime_error`): ловится
  и TrustLang, и C++ (`catch(e:Error)`/`catch(:std::exception)`); std-протокольные `std::bad_alloc`/
  `bad_any_cast`/`format_error` остаются std.
- **Заменяемые реализации:** дефолт — `\std();` (`builtin/rational.src`); альтернатива —
  `stdlib/builtin/rational_openssl.src` явным модулем ВМЕСТО `\std();`.
- **⚠ `:Tensor` — Core-тип:** предобъявлен в `types`, реализация — модуль `tensor` ЭТОГО пакета
  (`\std();`). Элементный доступ `t[i]`/`t[i,j,…]` — через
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
  (`tensorSourceKindOf`/`tensorReverseKindOf`): Str→коды символов, Dict→форма (recursive), Range→последовательность (`fromRange`), обратно rank-1→Str
  и shape→Dict; статическая проверка формы/литерала — `semantic/typer/tensor_source_check.hpp`; заполнение
  `...` — общий `ellipsis.cpp`. Выбор устройства/бэкенда (`auto`) — владелец loader (см. `runtime/MEMORY.md`).
- **⚠ `@[dependent@]` на КЛАССЕ наследуется производными типами** (виды итераторов `IterForward<Int32>`,
  `Box<Int32>`) — методы не помечать.
- **⚠ Контейнеры-шаблоны несут `@[container@]`** (`Vector`/`Array`/`Optional`/`Range`/`Str`, `:-` std-контейнеры);
  их элементы — типовые аргументы инстанса (не `value_type`). Метод безусловного удаления элементов
  (`.clear()`) несёт `@[releases@]` — снимает зависимость получателя; `pop_back`/`erase` не помечаются.
- **⚠ Виды итераторов — семейство типов над ОДНИМ C++-курсором:** прямые `IterForward<T>`/`IterBidirectional<T>`/
  `IterRandomAccess<T>` = `::- %trust::TIterator<T>`; обратные `IterReverseBidirectional<T>`/`IterReverseRandomAccess<T>`
  = `::- %trust::TReverseIterator<T>` (C++ `IteratorCore<T,true>`). Модуль `iterator`, `\std();`, `@[dependent@]`
  на каждом. C++-методы std-итераторов НЕ импортируются (всё печатается как `trust::TIterator<T>`/
  `trust::TReverseIterator<T>`; внутренности скрыты). Вид = НАПРАВЛЕНИЕ (прямой/обратный — разные типы, смешение
  отклоняется) + СПОСОБНОСТЬ (`IterForward` без `--`; `IterRandomAccess` + `at(offset)`/`advance(offset)`,
  bounds-check). **Создание — ТОЛЬКО конструктор вида от ОДНОГО объекта** (`IterRandomAccess(v)`,
  `IterReverseRandomAccess(v)`); парный `(first,last)`-конструктор приватный (недостижим из TrustLang) →
  «итератор из двух объектов» невыразим. **CTAD:** `IterX(c)` без аннотации выводит единственный типовой
  параметр из ЭЛЕМЕНТА аргумента (`call_typer`: :Vector/:Array/Str/Range либо нативный шаблон с одним типовым
  аргументом). Завершённость — `while(it)` через C++ `explicit operator bool` (метода `hasNext` НЕТ;
  `!it`/`!!it` требуют `Bool`, для нативных видов не заведено). База C++11: `std::begin/end`/`rbegin/rend`,
  `iterator_traits`, tag-dispatch. Корутины — `SyncGenerator`/`AsyncGenerator` (`async/MEMORY.md`).
  Async-слой (`trust::async`): `#include`/`-pthread` ON-USE по `[[link.headers]]`.
- **⚠ Нативные шаблоны копируются только при ТОЧНОЙ идентичности:** `checkAssignmentNarrowing` для
  value-типов нативных шаблонов требует `sc == dc` (разные шаблоны/аргументы — `SemanticCannotAssignNative`).
  Поэтому `IterForward = IterReverseBidirectional` и `std::vector = std::list` — ошибка анализатора, а не
  отложенный сбой C++ (иначе виды-итераторы смешивались бы).
- **⚠ Алгоритмы над `:Vector` (модуль `algorithm`, грузится `\std();`):** свободные generic-функции
  `sort`/`sort_by`/`reverse`/`unique`/`contains`/`index_of`/`find` (тела — EMBED на
  `std::stable_sort`/`std::reverse`/`std::unique` над владеющим `:Vector`; поиск — проверяемый доступ);
  обход — конструктор вида `IterRandomAccess(v)` / `IterReverseRandomAccess(v)` (единый
  `trust::TIterator`, без второго механизма — [fact.owner]/§4). Стабильная
  сортировка — детерминизм ([determinism.reproducibility]).
- **⚠ `:Array` — абстрактный native-ШАБЛОН `<Elem,N> Array = %std::array<Elem,N>`** (как `:Vector`):
  инстанс `Array<:Elem,N>` — ЕДИНЫЙ `getOrCreateNativeTemplateType`, identity — `NativeTemplateTag`+args
  (размерность — value-узел). Роста/итератора
  `:Array` НЕ имеет: обход — только индексом `a[i]` (проверяемый `trust::seq_at`); `begin`/алгоритмы над
  `:Array` не предоставляются.
- **⚠ ПОТОКИ POSIX:** модуль `thread.src` (`ThreadJob`, `ThreadAttributes`, `PThread`) + заголовок
  `thread.hpp`; контракт `@[thread@]`/`@[thread_safe@]` и эффекты тела — владелец
  `semantic/ref/thread_check`; `-pthread` приходит с загруженным stdlib.
- **⚠ Исполнитель корутин `AsyncPool` — на `std::execution` (stdexec):** движок (собственно
  `exec::static_thread_pool` + возобновление корутины) СКОМПИЛИРОВАН в `trust-runtime`
  (`src/runtime/thread_pool_engine.cpp`), а поставляемый `async/thread_pool.hpp` НЕ содержит stdexec —
  поэтому товарные программы не компилируют stdexec и emitted build-каталоги не растут. `[[link.headers]]`
  `thread_pool.hpp` → `trust-runtime` + `pthread`. Единый путь исполнения async-воркеров; pthread-примитивы
  (`thread.hpp`) остаются фундаментом.

- **⚠ `Vector` C++11-совместимость:** `vector.src` объявляет `@[cpp_std("c++11")@]` и подключает только `trust/vector_support.hpp` (а не C++17-зависимый `container_support.hpp`); `vecInsert`/`vecErase` проверяют границы и под C++17+ бросают `trust::Error`, под C++11 — `std::out_of_range` (заголовок `trust/error.hpp` C++17-зависим).

- **⚠ `@[static_view@]` → capability `TypeStore::isStaticViewType`:** `StrSpan`/`ByteSpan`/`TSeqView`/`std::string_view` распознаются АВТОМАТИЧЕСКИ по структуре нативного импорта (`@[dependent@]` + const `.size^(): UInt64` + const `.data^(): ptr const Elem^`); ручной атрибут проверяется тем же предикатом (явная ошибка `SemanticStaticViewRequires`). Target-directed конверсии литерала и fix-it проверяют capability, не имя класса.

## Decisions

- Раскладку архива описывает сам манифест `trust.toml`; система сборки передаёт только каталог пакета
  и путь архива.
- **⚠ Потоки: примитивы — pthread; воркеры — `std::execution` (stdexec):** исполнитель корутин
  (`AsyncPool`) реализован на C++26 `std::execution` (scheduler/sender, референсная реализация
  NVIDIA/stdexec); движок скомпилирован в `trust-runtime`, поставляемый заголовок — без stdexec.
  Языковой контракт `@[thread@]` не меняется.

## Relations

- `runtime`, `types`, `package`, `trust`, `semantic/ref`; детали — `builtin/MEMORY.md`, `async/MEMORY.md`.
