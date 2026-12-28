# MEMORY.md

> scope: include/stdlib
> role: persistent-memory
> last_reviewed: 2026-12-29
> review_period: 30

## Architecture

`include/stdlib` — КОНТЕЙНЕР стандартной библиотеки, не пакет: собственного `trust.toml` нет.
Он держит `stdlib_lib` (header-only interface) и единственный поставляемый пакет-подкаталог:

- `core/` — `stdlib.trust`: модули `.src` (в т.ч. модуль `tensor` — реализация built-in типа `Tensor`),
  `builtin/*.src`, C++-заголовки библиотечных типов; архивный namespace остаётся `stdlib/` и
  `include/stdlib/` (публичный `@stdlib/…`). Link-контракт тензора (`trust_tensor`) входит в `core/trust.toml`.
- `core/builtin/*.src` — реализации встроенных типов. Для типов-понятий C++ stdlib имя модуля = имя
  C++-заголовка (`any` `<any>`, `typeinfo` `<typeinfo>`, `stdfloat` `<stdfloat>`,
  `cctype` `<cctype>`, `meta` `<meta>` — аналог C++26 `std::meta::info`); TrustLang-специфичные типы
  без C++-заголовка (`dict`, `ordered_map`, `range`, `rational`, `bignum`, `str_tchar_*`) сохраняют своё имя.
- `core/stdcpp/` — модули, названные как C++-ЗАГОЛОВКИ (идентичность): `\\stdcpp\string()`,
  `\\stdcpp\string_view()`, `\\stdcpp\vector()`, `\\stdcpp\map()`, `\\stdcpp\exception()`
  (`std::exception` + алиасы `Exception`/`exception`), `\\stdcpp\complex()` (`std::complex<T>`),
  `\\stdcpp\typeinfo()` (`std::bad_cast`), `\\stdcpp\new()` (`std::bad_alloc`), `\\stdcpp\any()`
  (`std::bad_any_cast`). Каждый объявляет trust-имя в блоке `std:: { ... }` (trust-имя =
  квалифицированное C++-имя ⇒ без обёртки) с полными интерфейсами; `std::bad_weak_ptr` —
  в `\\stdcpp\memory()`, `std::bad_optional_access` — в `\\stdcpp\optional()`, `std::format_error` —
  в `\\stdcpp\format()`, `std::filesystem::filesystem_error` — в `\\stdcpp\filesystem()`.
  Унификация с built-in контейнером — по идентичности (`builtinIdByName`), без зашитых имён.

## Facts and invariants

- Пакет = каталог с `trust.toml` в корне. `include/stdlib` пакетом не является; пакеты
  добавляются root CMake после появления target `trustc`.
- **⚠ [naming.generic-vs-concrete] — конкретные T-имена и строчные C++-алиасы объявляются в `.src` (НЕ в компиляторе):**
  builtin-маркер (`std::vector`/`std::array`/`std::basic_string`/`std::optional`) — обобщённый (без `T`, авто-вывод); конкретный
  нативный шаблон — ВТОРОЕ ИМЯ того же `TypeId` через `:T ::- :Marker;` (`Vector`/`TVector`/`vector` в `stdcpp/vector.src`,
  `Array`/`TArray`/`array` в `stdcpp/array.src`, `Optional`/`TOptional`/`optional` в `stdcpp/optional.src`).
  Строчный C++-алиас (для контейнеров/std) — `:vector ::- :std::vector;` (`stdcpp/vector.src`),
  `:pair ::- :std::pair;`, `:TMap`/`:map`, `:TSet`/`:set`, `:TList`/`:list`, `:TDeque`/`:deque`,
  `:TTuple`/`:tuple`. `aliasTypeName(target,…)` возвращает САМ `target` ⇒ один `TypeId` ([fact.owner]). Компилятор
  имена НЕ знает — они приходят при импорте `.src` (правки требуют перепаковки stdlib-архива).
- **⚠ C++-носители, объявленные в `.src` как `trust::…`, носят ведущую `T`:** `trust::IteratorCore<T, Cap, Dir>` (единый курсор); строки — встроенные типы ядра с C++-именами `std::basic_string`/`std::string`/… (без обёртки); view-тип — `std::span<Elem>` (мутабельный, C++-ABI `std::span<Elem>`); read-only-срез — `std::span<Elem^>` (C++-ABI `std::span<const Elem>`, конст-аргумент шаблона).
- **⚠ Строки — встроенный шаблон ядра `std::basic_string`, реализация — модуль `<string>` (`stdcpp/string.src`):**
  (включая pointer/count-перегрузки `append/assign/insert/replace/compare/find*/rfind*` и free-функции `<string>`:
  `to_string`/`to_wstring` всех арифметических типов, `stoi/stol/stoll/stoul/stoull/stof/stod` для обоих
  семейств `string`/`wstring` (`stold` не выразим: C++ `long double` в языке отсутствует), `erase/erase_if`).
  граница элемента — ЯЗЫКОВОЙ набор `Chars ::= :Char + :Char8 + :Char16 + :Char32 + :WChar + :TChar;`
  (проверяет общий `boundViolationReason`, не спец-ветка компилятора). Модуль объявляет ОДИН шаблон
  `<CharT:Chars, Traits = :std::char_traits<:CharT>, Alloc = :std::allocator<:CharT>> basic_string = %std::basic_string<CharT, Traits, Alloc>`
  (список методов — один раз; `:size_type` — член шаблона); `std::string`/`std::wstring`/`std::u16string`/`std::u32string`/
  `std::u8string` — seed-имена ядра; TChar-строка — безымянный инстанс `std::basic_string<TChar>` (`TypeStore::tcharStringType`).
  `std::char_traits` объявлен в `<string>`, `std::allocator` — в `<memory>` (`stdcpp/memory.src`); `<string_view>` — единый
  шаблон `std::basic_string_view` + алиасы. Загрузка модулей явная (provider-gate); TChar-провайдеры (`str_tchar_*`) —
  только C++-проекция символа.
- **⚠ Ограничения ключа контейнеров — СИСТЕМНЫЕ интерфейсы-core `<K <~ :IComparable>`/`<K <~ :IEquatable>`
  (НЕ перечисление типов):** `:IComparable`/`:IEquatable` зарегистрированы ядром (`types`), приём типа —
  по наличию оператора: intrinsic-оператор языка (владелец — `types/call/comparison_match.hpp`) ИЛИ
  объявленный оператор из тип-ключевого индекса `MethodTable::providesTypeOperator` (member/free,
  scope-независимо). `map/multimap/set/multiset` → `:IComparable`; `unordered_*` → `:IEquatable`.

- **⚠ Два контейнера последовательности — два абстрактных native-ШАБЛОНА (равноценно встроенному шаблону строк `std::basic_string`):** `stdcpp/array.src`
  реализует `std::array` (`<Elem, N> array = %std::array<Elem, N>`; фиксированный C++ `std::array`, `<array>`, без
  роста), `stdcpp/vector.src` — `std::vector` (`<Elem, Alloc = :std::allocator<:Elem>> vector = %std::vector<Elem, Alloc>`;
  динамический C++ `std::vector`, `<vector>`, с ростом; параметр аллокатора — симметрично `std::basic_string`). Это РАЗНЫЕ
  абстрактные шаблоны (различие в `templateOf`, не в спец-поле); интерфейс ЕДИН — в `.src`. `stdcpp/vector.src`/`stdcpp/array.src` — модели имён/заголовков: `std::vector`/`std::array` —
  КАНОНИЧЕСКИЕ ИМЕНА встроенных шаблонов; `Vector`/`TVector`/`vector` и `Array`/`TArray`/`array` — их `.src`-алиасы
  (тот же TypeId). Унификация идёт общей веткой резолвера обобщённого контейнера, БЕЗ спец-ветки по `cppTemplate`.
- **⚠ `stdcpp/*.src` — header-модули нативных шаблонов:** `set/multiset/multimap/deque/list/forward_list/stack/queue/`
  `unordered_set/unordered_map/unordered_multiset/unordered_multimap` объявляют интерфейс внутри
  `std:: {}` (оба адаптера `queue`/`priority_queue` — в модуле `queue.src`, заголовок `<queue>`); `string/string_view/span/vector/array/optional/map` — там же; загрузка — `\\stdcpp\X();` (`string` входит в `\\std()`,
  остальные грузятся явно по требованию). Header-модули `vector`/`array`/`optional` — единственные владельцы интерфейсов
  встроенных `std::vector`/`std::array`/`std::optional` (симметрично `<string>`); `std::span<Elem>` — встроенный шаблон ядра
  (интерфейс — `stdcpp/span.src`; мутабельный `std::span<Elem>`, read-only `std::span<Elem^>` = `std::span<const Elem>`). Служебные trust-чанки (`is_*_comparable`/`is_hashable`, `:IHashable`)
  влиты в `functional.src` (отдельных `type_capabilities`/`key_constraints`-модулей нет — имена модулей = C++-заголовки).
  Методы, возвращающие ССЫЛКУ/view на внутренние данные (`data`, `c_str`, `chars`), несут `@[dependent@]`;
  пара const/non-const (`data^()`/`data()`) — не мутация источника (только не-const БЕЗ const-двойника);
  итераторы — НЕ члены и НЕ свободные `begin/rbegin`: контейнер НЕ предоставляет фабрик обхода, курсор
  создаётся **CTAD-конструктором от ОДНОГО объекта** единого шаблона `Iterator<T, Cap, Dir>` (Cap — типовой
  тег `:ForwardCap`/`:BidirectionalCap`/`:RandomAccessCap` (дефолт); Dir — `:ForwardDir` (дефолт)/`:ReverseDir`):
  `it : Iterator<:Int32> := Iterator(v);` — прямое random-access, `r : Iterator<:Int32, :RandomAccessCap, :ReverseDir> := Iterator(v);`
  — обратное. Обёрток-подвидов нет. C++-итератор STL не есть type-erased `trust::IteratorCore<T, Cap, Dir>`.
  **Итерация (P-03):** элемент выводится CTAD из `value_type` источника, `Cap`/`Dir` — из типа-цели (или дефолтны);
  потребление — `while(it){ x:=*it; ++it; }` (условие — C++ `explicit operator bool`; `end`/`hasNext` не нужны);
  `--` на forward-only источнике — fail-closed `std::runtime_error` (без UB).
  **`stdcpp/random` (P-10):** генераторы
  `random_device`/`mt19937`/`mt19937_64` + шаблонные распределения `uniform_int_distribution<T>`/`uniform_real_distribution<T>` (`_call_(mt19937)` → C++ `operator()`, неконстантный URBG-ref).
  **`stdcpp/fstream` (P-04):** `.open(path)` + `seekg/seekp/tellg/tellp`; свободные `getline/readAll/write`
  (бэкенды — `trust/io.hpp`).
- **⚠ `--emit-public-header <dir>` (P-08/I-06):** публичный каталог заголовков для C++-потребителя —
  копирует модульные `<enc>.hppt` и СОДЕРЖИМОЕ материализованного `stdlib/include` (`trust/`+`stdlib/`);
  потребитель собирается одним `-I<dir>`. Копирование выполняется ПОСЛЕ toolchain-сборки (stdlib материализуется
  ею). Владелец — `spipeline/cli/cli.cpp` (опция) + `builddriver` (`emitPublicHeaders`).
- **⚠ `stdcpp/string` (`<string>`) — единственный владелец интерфейса строк:** `basic_string` с полным списком методов
  объявлен один раз (дублирующих классов `std::string`/`std::wstring` и крос-семейных overload-ов нет).
  Сравнения/`+`/`+=`/`*`/`*=` — встроенные операторы семейства (`Group::kStrings`); реализация — единый серверный
  шаблон `std::basic_string` (полный C++ ABI).
- **⚠ C++11-fallback std-сущностей (`std::optional`, `std::expected`, `std::string_view`, `std::span`, `std::format`/`std::format_error`, `std::filesystem`):** `.src`-модель выбирает C++-имя по целевому стандарту через `@_OPTION_SWITCH_(@_TARGET_CPP_STANDARD_, ...)` (c++11/c++14 → `%trust::Optional`/`%trust::Expected`, иначе `%std::...`); companion-заголовки `builtin/optional.hpp`/`builtin/expected.hpp` под `#if __cplusplus >= 201703/202302` включают std-заголовки и всегда дают C++11 trust-реализацию с тем же списком методов; `std::bad_optional_access`/`std::bad_expected_access<E>` так же переключаются на `trust::BadOptionalAccess`/`trust::BadExpectedAccess<E>`. **Новые std-модули:** `stdcpp/{expected,bitset,valarray}.src` (`std::expected`/`std::unexpected`/`std::bad_expected_access`, `std::bitset<N>` value-NTTP, `std::valarray<T>`), грузятся `\\std();`. Ограничения сняты: `expected<void,E>` поддержан (специализация `trust::Expected<void,E>`); `bitset` — свободные `_eq_`/`_ne_`; `valarray` — свободные `_add_`/`_sub_`/`_mul_`/`_div_`/`_neg_` (сравнения в C++ поэлементные и не объявляются). Дополнительные C++11-fallback: `trust::StringView` (`builtin/string_view.hpp`), `trust::Span` (`builtin/span.hpp`), `trust::format`/`trust::FormatError` (`builtin/format.hpp`; поля `{}`/`{N}`, спец-формат fail-closed), `trust::Path`/`trust::FilesystemError`/`trust::fs*` (`builtin/filesystem.hpp`, POSIX). Добавлены `stdcpp/ratio.src`, `stdcpp/limits.src`, `chrono::duration`+типовые длительности, `exception_ptr`/`current_exception`/`rethrow_exception`, `reference_wrapper`/`ref`/`cref`.
- **⚠ `stdcpp` — заголовочные модули (нативные импорты), СВОБОДНЫЕ функции/алиасы без обёртки:**
  `cmath` (полная `<cmath>` + `lerp` C++20), `algorithm` (`min`/`max`/`clamp`), `utility`
  (`std::pair`/`make_pair`/`std::swap` — `swap` объявлен здесь, реальный заголовок `<utility>`;
  свободные `_eq_`/`_ne_`/`_lt_`/`_le_`/`_gt_`/`_ge_` для `std::pair` — зеркало C++-сравнений, как у
  `std::map`; одноимённые операторы РАЗНЫХ модулей образуют единый набор перегрузок, не «дубль»), `tuple`
  (`tuple`/`make_tuple`), `chrono` (часы + `now`; канонические имена — вложенные член-типы `std::chrono::<clock>::time_point`), `format` (C++20 `std::format`), `filesystem`
  (`std::filesystem::path` + свободные операции `<filesystem>` в блоке `std::filesystem:: {}`),
  `fstream` (файловые потоки), `string`/`string_view`/`memory` (полный интерфейс), `stdexcept`. `@[include("…")@]`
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
  материализации C++-имени); модули builtin грузятся зонтичным `\\std();` БЕЗУСЛОВНО, поэтому `\\std();` под
  младший стандарт чист (include — on-use).
- **⚠ Окно стандарта у `@[include@]` + авто-вывод `@[cpp_std@]` ([target.facts-owner], `target/cpp_include.hpp`):**
  `@[include("@stdlib/X.hpp", "c++NN"[, "c++MM"])@]` объявляет ОКНО, в котором заголовок ВКЛЮЧАЕТСЯ (эмиссия
  `#include` — только при target ∈ окна); окно объявления/метода ВЫВОДИТСЯ из него же (ручной `@[cpp_std@]`
  перебивает) — дублирование не нужно. Так `\\std();` под c++11 не тянет c++20-заголовки (`stdlib/async/*.hpp`),
  а использование `AsyncTask` под c++11 — TrustLang-ошибка (`stdlib/iterator.hpp` — C++11-совместим:
  type-erased ядро без concepts/ranges, ranges-возможности — отдельные overload-ы под `__cpp_lib_ranges`; проверка
  `@[cpp_std@]` типа — только при ИСПОЛЬЗОВАНИИ, не при ре-экспорте/загрузке). `thread.hpp` — окно c++17.
- **⚠ `size_type` — член шаблона `std::basic_string`** (`:size_type ::- :UInt64` в теле шаблона, как `value_type`):
  работает для всех инстансов (`std::string::size_type`, `std::basic_string<Char>::size_type`, `std::wstring::size_type`).
  Квалифицированное имя члена-типа нон-темплейтного/алиасного владельца резолвится semantic-ом через
  `resolveMemberTypeOf`/`memberTypeStep` (fallback-разбор `Owner::member` в `type_resolver.cpp`).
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
- **⚠ Исключения — стандартные C++ с canonical `std::exception`:** встроенный базовый тип — `std::exception` (как `std::basic_string` у строк); реализация-алиас C++ — `stdcpp/exception.src`, `Exception`/`exception` — алиасы того же TypeId; производные — `stdcpp/stdexcept.src` (`runtime_error`/`out_of_range`/…). Отдельного `trust::Error` нет; вывод пойманного исключения — `e.what()`.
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