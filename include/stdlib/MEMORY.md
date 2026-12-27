# MEMORY.md

> scope: include/stdlib
> role: persistent-memory
> last_reviewed: 2026-12-23
> review_period: 30

## Architecture

`include/stdlib` — КОНТЕЙНЕР стандартной библиотеки, не пакет: собственного `trust.toml` нет.
Он держит `stdlib_lib` (header-only interface) и единственный поставляемый пакет-подкаталог:

- `core/` — `stdlib.trust`: модули `.src` (в т.ч. модуль `tensor` — реализация built-in типа `Tensor`),
  `builtin/*.src`, C++-заголовки библиотечных типов; архивный namespace остаётся `stdlib/` и
  `include/stdlib/` (публичный `@stdlib/…`). Link-контракт тензора (`trust_tensor`) входит в `core/trust.toml`.
- `core/stdcpp/` — модули, названные как C++-ЗАГОЛОВКИ (идентичность): `\\stdcpp\string()`,
  `\\stdcpp\string_view()`, `\\stdcpp\vector()`, `\\stdcpp\map()`. Каждый объявляет trust-имя в блоке
  `std:: { ... }` (trust-имя = квалифицированное C++-имя ⇒ без обёртки) с полными интерфейсами.
  Унификация с built-in контейнером — по идентичности (`builtinIdByName`), без зашитых имён.

## Facts and invariants

- Пакет = каталог с `trust.toml` в корне. `include/stdlib` пакетом не является; пакеты
  добавляются root CMake после появления target `trustc`.
- **⚠ [naming.generic-vs-concrete] — конкретные T-имена и строчные C++-алиасы объявляются в `.src` (НЕ в компиляторе):**
  builtin-маркер (`Vector`/`Array`/`Str`/`Optional`) — обобщённый (без `T`, авто-вывод); конкретный
  нативный шаблон — ВТОРОЕ ИМЯ того же `TypeId` через `:T ::- :Marker;` (`TVector` в `builtin/vector.src`,
  `TArray`/`array` в `builtin/array.src`, `TString` в `builtin/string.src`, `TOptional`/`optional` в зонте
  `std.src`). Строчный C++-алиас (для контейнеров/std) — `:vector ::- :Vector;` (`stdcpp/vector.src`),
  `:pair ::- :std::pair;`, `:TMap`/`:map`, `:TSet`/`:set`, `:TList`/`:list`, `:TDeque`/`:deque`,
  `:TTuple`/`:tuple`. `aliasTypeName(target,…)` возвращает САМ `target` ⇒ один `TypeId` ([fact.owner]). Компилятор
  имена НЕ знает — они приходят при импорте `.src` (правки требуют перепаковки stdlib-архива).
- **⚠ C++-носители, объявленные в `.src` как `trust::…`, носят ведущую `T`:** классы `trust::TString<Elem,Alloc>`
  (строки), `trust::TSeqView<Elem>` (срез), `trust::TIterator<T>`/`trust::TReverseIterator<T>` (курсоры).
- **⚠ Граница элемента строк `Str<Elem>` — ЯЗЫКОВОЙ набор `Chars` (`builtin/string.src`), НЕ спец-ветка
  компилятора:** `Chars ::= :Char + :Char8 + :Char16 + :Char32 + :WChar + :TChar;` — проверяет общий
  `boundViolationReason` в точке инстанциации. `string.src` объявляет
  `<Elem:Chars, Alloc = :allocator<:Elem>> Str = %trust::TString<Elem, Alloc>` — арность/дефолт/граница из
  ОДНОЙ `.src`-декларации. Резолвер спец-веток по имени `:Str` НЕ имеет.
- **⚠ Ограничения ключа контейнеров — СИСТЕМНЫЕ интерфейсы-core `<K <~ :IComparable>`/`<K <~ :IEquatable>`
  (НЕ перечисление типов):** `:IComparable`/`:IEquatable` зарегистрированы ядром (`types`), приём типа —
  по наличию оператора: intrinsic-оператор языка (владелец — `types/call/comparison_match.hpp`) ИЛИ
  объявленный оператор из тип-ключевого индекса `MethodTable::providesTypeOperator` (member/free,
  scope-независимо). `map/multimap/set/multiset` → `:IComparable`; `unordered_*` → `:IEquatable`.

- **⚠ Два контейнера последовательности — два абстрактных native-ШАБЛОНА (равноценно `:Str`):** `builtin/array.src`
  реализует `:Array` (`<Elem, N> Array = %std::array<Elem, N>`; фиксированный C++ `std::array`, `<array>`, без
  роста), `builtin/vector.src` — `:Vector` (`<Elem, Alloc = :allocator<:Elem>> Vector = %std::vector<Elem, Alloc>`;
  динамический C++ `std::vector`, `<vector>`, с ростом; параметр аллокатора — симметрично `Str`). Это РАЗНЫЕ
  абстрактные шаблоны (различие в `templateOf`, не в спец-поле); интерфейс ЕДИН — в `.src`. `stdcpp/vector.src`/`stdcpp/array.src` — модели имён/заголовков: `std::vector`/`std::array` —
  КВАЛИФИЦИРОВАННЫЕ АЛИАСЫ `:std::vector ::- :Vector;`/`:std::array ::- :Array;` (тот же TypeId; интерфейс —
  единственный владелец builtin). Унификация `std::vector<T>`≡`:Vector<T>` идёт через алиас (общая ветка резолвера
  обобщённого контейнера), БЕЗ спец-ветки по `cppTemplate`.
- **⚠ `stdcpp/*.src` — точные алиасы нативных шаблонов:** `set/multiset/multimap/deque/list/forward_list/stack/
  queue/priority_queue/unordered_set/unordered_map/unordered_multiset/unordered_multimap/array` добавлены рядом с
  `string/string_view/vector/map`. Загрузка — `\\stdcpp\X();`, в `\std()` НЕ входят (по требованию).
  Методы, возвращающие ССЫЛКУ/view на внутренние данные (`data`, `c_str`, `chars`), несут `@[dependent@]`;
  итераторы — НЕ члены и НЕ свободные `begin/rbegin`: контейнер НЕ предоставляет фабрик обхода, курсор
  создаётся **конструктором вида** от ОДНОГО объекта: `IterForward`/`IterBidirectional`/`IterRandomAccess`
  (`IterReverseBidirectional`/`IterReverseRandomAccess` для обратного направления). C++-итератор STL не есть
  type-erased `trust::TIterator`. **Итерация (P-03):** `it := IterRandomAccess(v)` (CTAD выводит элемент из
  аргумента) — `%trust::TIterator<T>`, обратный — `%trust::TReverseIterator<T>`; потребление —
  `while(it){ x:=*it; ++it; }` (условие — C++ `explicit operator bool`; `end`/`hasNext` не нужны).
  **`stdcpp/random` (P-10):** генераторы
  `random_device`/`mt19937`/`mt19937_64` + распределения; `_call_` → C++ `operator()`, нативный ctor.
  **`stdcpp/fstream` (P-04):** `.open(path)` + `seekg/seekp/tellg/tellp`; свободные `getline/readAll/write`
  (бэкенды — `trust/io.hpp`).
- **⚠ `--emit-public-header <dir>` (P-08/I-06):** публичный каталог заголовков для C++-потребителя —
  копирует модульные `<enc>.hppt` и СОДЕРЖИМОЕ материализованного `stdlib/include` (`trust/`+`stdlib/`);
  потребитель собирается одним `-I<dir>`. Копирование выполняется ПОСЛЕ toolchain-сборки (stdlib материализуется
  ею). Владелец — `spipeline/cli/cli.cpp` (опция) + `builddriver` (`emitPublicHeaders`).
- **⚠ `stdcpp/string` — интероп со строковыми семействами:** методы `append/find/rfind/compare/replace/insert/
  assign/starts_with/ends_with/contains` имеют перегрузки для `StrChar` (он ПРОИЗВОДЕН от `std::basic_string<char>`
  = `std::string`, поэтому C++-приёмник берёт его без срезки; анализатор требует ТОЧНЫЙ тип параметра); плюс
  свободные `_iadd_` и сравнения `_eq_/_ne_/_lt_/_gt_/_le_/_ge_` для `std::string` × `std::string`/
  `StrChar` (встроенный примитив `+`/`+=` и сравнения покрывают только семейства StrChar; глобальной
  неявной конверсии семейств строк нет; `+` с `StrChar` не перегружается — `append`/`:std::string`).
- **⚠ `stdcpp` — заголовочные модули (нативные импорты), СВОБОДНЫЕ функции/алиасы без обёртки:**
  `cmath` (полная `<cmath>` + `lerp` C++20), `algorithm` (`min`/`max`/`clamp`), `utility`
  (`std::pair`/`make_pair`/`std::swap` — `swap` объявлен здесь, реальный заголовок `<utility>`;
  свободные `_eq_`/`_ne_`/`_lt_`/`_le_`/`_gt_`/`_ge_` для `std::pair` — зеркало C++-сравнений, как у
  `std::map`; одноимённые операторы РАЗНЫХ модулей образуют единый набор перегрузок, не «дубль»), `tuple`
  (`tuple`/`make_tuple`), `chrono` (часы + `now`), `format` (C++20 `std::format`), `filesystem`
  (`std::filesystem::path` + свободные операции `<filesystem>` в блоке `std::filesystem:: {}`),
  `fstream` (файловые потоки), `string`/`string_view` (полный интерфейс), `stdexcept`. `@[include("…")@]`
  на ОБЛАСТИ `std::` распространяется на все её объявления. `@[cpp_std("c++NN")@]` — декларативное
  требование стандарта: применимо к функции/типу/переменной/НАТИВНОМУ импорту/алиасу И К ЧЛЕНУ нативного
  класса (`::-`; напр. `string::starts_with`/`ends_with` → c++20, `contains` → c++23); проверка —
  ДИНАМИЧЕСКАЯ при использовании имени: для функции/метода — на сайте вызова (через
  `RunServices::declNodes()`), для ТИПА — при материализации его C++-имени (`TypeNameResolver`), а НЕ при
  эмиссии объявления/загрузке модуля-владельца. Требование типа материализовано семантикой в целевые факты
  типа (`CppTypeFacts::minCppStandard`, [target.facts-owner]) — как `@[include@]`/`@[link@]`: тип регистрируется ВСЕГДА.
- **⚠ `std::swap` — квалифицированное имя, НЕ keyword-макрос `swap(a,b)`:** объявляется квалифицированным
  именем (`<T> std::swap(…):Void := %std::swap…`, модуль `utility`); keyword-макрос сопоставляется только с
  НЕквалифицированным именем (см. `syntax/MEMORY.md`), поэтому `std::swap(x,y)` — вызов, а `swap(a,b)` —
  обмен `:=:`. Следствие: ВСЕ экземплярные члены нативных классов (методы и поля) объявляются с ВЕДУЩЕЙ
  ТОЧКОЙ (`.size(...)`, `.data^(): …`, поле `.first`) — лексически единый токен DOTNAME, защищённый от
  макроса; вызов — `a.size()`. ИСКЛЮЧЕНИЕ — члены-операторы со служебным dunder-именем (`_eq_`/`_ne_`/
  `_getitem_`; `isCompilerReservedName`): адресуются символом, точкой не помечаются. Так `std::string`/
  `std::wstring` несут член `.swap` и константу `@::npos:UInt64` (она же у `string_view`), а `std`-область — вложенный
  `:string::size_type ::- :UInt64`.
- **⚠ Стандарт C++ у stdlib-модулей: база — C++11 (не указывается):** минимально поддерживаемый целевой
  стандарт = `c++11` (первый уровень `TRUST_CPP_STANDARD_TABLE`), требование ≤ базы вакуумно, поэтому
  `@[cpp_std("c++11")]` и `"c++11"` в `@[include]` в `.src` НЕ пишутся (отсутствие = нет требований выше базы).
  Стандарт выше базы объявляется ТОЛЬКО в `.src` модели: у заголовка, требующего > c++11, — в окне
  `@[include("hdr", "c++NN")]` (напр. `<filesystem>`/`<string_view>` c++17, `<format>` c++20, `<stdfloat>` c++23);
  для глобальных объявлений без include — атрибут глобальной области `@[cpp_std("c++NN")] :: { ... }`
  (напр. `builtin/bignum`, `builtin/rational`); локальные повышения (`c++17`/`c++20`/`c++23` методы) —
  перекрытия. Scope-атрибут области (включая `:: {}`) распространяется `propagateScopeStdAttributes` на
  объявления с учётом И `cpp_std`, И include-окна (`effectiveDeclStdWindow`); собственное окно объявления не
  перезаписывается (обязательно в ОБОИХ путях конверсии Term→AST — `termToAst` и `module_loader`).
  Проверка — ДИНАМИЧЕСКАЯ при использовании имени (функция/оператор — на сайте вызова, тип — при
  материализации C++-имени); модули builtin грузятся зонтичным `\std();` БЕЗУСЛОВНО, поэтому `\std();` под
  младший стандарт чист (include — on-use).
- **⚠ Окно стандарта у `@[include@]` + авто-вывод `@[cpp_std@]` ([target.facts-owner], `target/cpp_include.hpp`):**
  `@[include("@stdlib/X.hpp", "c++NN"[, "c++MM"])@]` объявляет ОКНО, в котором заголовок ВКЛЮЧАЕТСЯ (эмиссия
  `#include` — только при target ∈ окна); окно объявления/метода ВЫВОДИТСЯ из него же (ручной `@[cpp_std@]`
  перебивает) — дублирование не нужно. Так `\std();` под c++11 не тянет c++20-заголовки (`stdlib/async/*.hpp`),
  а использование `AsyncTask` под c++11 — TrustLang-ошибка (`stdlib/iterator.hpp` — C++11-совместим:
  type-erased ядро без concepts/ranges, ranges-возможности — отдельные overload-ы под `__cpp_lib_ranges`; проверка
  `@[cpp_std@]` типа — только при ИСПОЛЬЗОВАНИИ, не при ре-экспорте/загрузке). `thread.hpp` — окно c++17.
- **⚠ Вложенные имена типов в области имён хранятся по КОРОТКОМУ сегменту:** два разных
  `std::string::size_type` и `std::wstring::size_type` не сосуществуют (`duplicate declaration 'std::size_type'`).
  Поэтому `size_type` объявлен ОДИН раз (`:string::size_type ::- :UInt64`), оба строковых семейства используют
  общий `UInt64`.
- **⚠ Требуемый стандарт C++ у stdlib-модулей объявляется ТОЛЬКО в `.src` (`@[cpp_std(...)@]`) и проверяется
  ДИНАМИЧЕСКИ при ИСПОЛЬЗОВАНИИ имени (НЕ при загрузке модуля):** версии стандарта хардкодятся ТОЛЬКО для генератора
  (его собственных конструкций); компилятор-side таблицы «заголовок/библиотека → стандарт» НЕТ. Вариативность
  по стандарту/платформе/ОС — через `@[cpp_std@]` + predef-макросы `@_TARGET_OS_`/`@_TARGET_ARCH_`/
  `@_TARGET_CPP_STANDARD_` и `@_OPTION_SWITCH_`/`@_OPTION_IIF_`.
- **⚠ stderr — встроенный DSL-макрос `@eprint(fmt, args…)` (симметрично `@print`):** выводит в
  `trust::errs()`; рантайм-символ `_eprint_`/`trust::_eprint_` (`io.hpp`). Отдельного модуля нет —
  как у `print`.
- `core/` — только физическая раскладка исходников; архивные пути и публичное пространство
  имён `stdlib`/`include/stdlib` не меняются.
- **⚠ Системные исключения форматируемы:** `error.hpp` специализирует `std::formatter<trust::Error>`
  (печатает `what()`) — `@print("{}", e)` для пойманного `Error` компилируется; прочие типы без
  специализации `std::format` падает на `static_assert`.
- **⚠ Ковариантный upcast `shared`** (`shared<Derived>` → `shared<Base>` при `D*`→`B*`) — штатный
  конвертирующий конструктор `std::shared_ptr<T>`; сохраняет control block. Передача производного в
  параметр базового `shared` разрешена. Синхронизированный `trust::AccessShared<V,Policy,Impl>`
  ковариантен на том же правиле при СОВПАДЕНИИ эффективного `Lock` (см. `core/MEMORY.md`).
- Каждый пакет сам регистрирует свой target в `TRUST_PACKAGE_TARGETS`.

## Decisions

- `tensor` находится в дереве stdlib, потому что его потребитель — конечное приложение, а не
  компилятор.

## Relations

- Ядро stdlib и модуль `tensor` — `core/MEMORY.md`.
- Механизм пакетов — `include/package/MEMORY.md`.