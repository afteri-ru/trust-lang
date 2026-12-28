# MEMORY.md

> scope: include/stdlib/core/builtin
> role: persistent-memory
> last_reviewed: 2026-12-29
> review_period: 30

## Architecture

Реализации предобъявленных встроенных типов на самом TrustLang (`rational` — дефолт GMP,
`rational_openssl` — альтернатива, `dict`, `range`) и их C++-заголовки; `std::complex<T>` — в `stdcpp/complex.src` (как строки/вектор). Контейнеры/строки и
`std::optional` реализованы header-модулями `stdcpp/*.src` (`<vector>`/`<array>`/`<optional>`/`<string>`).
Интерфейс BigInteger/Rational объявлен ОДИН раз template-ами `TBigInteger`/`TRational` в `bignum.src`;
конкретные типы инстанцируются из них через adoption (см. Facts).
API типов (имена, сигнатуры, привязки `name(...) := %member ...;`) объявляется ЗДЕСЬ; ядро `types` несёт
только identity/группу и невыразимый в `.src` минимум (`Tensor.shape`). Default-реализации грузит `\\std();`.

## Facts and invariants

- **⚠ BigInteger/Rational — единый интерфейс-шаблон + adoption:** `bignum.src` объявляет
  `TBigInteger`/`TRational` (форвард-методы `:= ...`; C++-имя члена = trust-имени); бэкенд задаёт
  C++-НОСИТЕЛЬ алиасом нативного класса (`BigIntegerGmp ::- %trust::BigInteger { };`,
  `BigIntegerOssl ::- %openssl::BigInteger { };`) и определяет КОНКРЕТНЫЙ тип как adoption
  (`BigInteger ::- TBigInteger<:BigIntegerGmp> { };`). identity builtin (TypeId/Group/Data) НЕ меняется;
  adoption НЕ эмитит C++-класс — переносит члены инстанса (T→SELF=builtin) в overlay builtin + делегаты,
  а C++-имя/include/libs берёт из типа-носителя. Соглашение имён: шаблон-определение — префикс `T`
  (`TBigInteger`/`TRational`), конкретный тип — без `T` (`BigInteger`/`Rational`). `display` возвращает
  std::string, поэтому `bignum.src` грузит `\\stdcpp\string();`.
- **⚠ `std::optional<T>` — единый native-шаблон** (`stdcpp/optional.src`: `<T> optional = %std::optional<T>` в `std:: {}` +
  [naming.generic-vs-concrete]-алиасы `:Optional`/`:TOptional`/`:optional`); доступ: `has_value()`/`value()`/`value_or(def)`/`reset()`/`swap()` (нативные; вариадный `emplace` не выражается одним параметром) и `*opt` (проверенное
  снятие — владелец `typer/ref_typer`). Короткая форма ссылки в аргументе — `std::optional<&*T>` (грамматика
  `template_arg: ptr type_ref_core`); голый `std::optional` как условие — ошибка. Детали семантики — `semantic/MEMORY.md`.
- **⚠ Встроенный тип — предобъявление + отдельная реализация:** здесь реализация оператором `=`
  (НЕ создаёт новый тип); `::=` создаёт новый тип и для встроенного имени запрещён.
- **⚠ `Dict` `[]` — НАЗВАННОЕ исключение единого оператора `_getitem_`:** элемент гетерогенный
  (носитель `Any`), типизация — `ContainerTyper::dictFieldTypeOf`, эмиссия — `.at(key).getAs<Cpp>()`
  (`member_emit.cpp`); статически объявить возвращаемый тип оператора нельзя. Индексация — спецпуть
  (`resolveDictAccess`/`emitDictElementAccess`), не через `_getitem_`.
- **⚠ Companion-заголовки C++11-fallback:** `optional.hpp`, `expected.hpp` (вкл. `trust::Expected<void,E>`), `string_view.hpp` (`trust::StringView`), `span.hpp` (`trust::Span`), `format.hpp` (`trust::format`/`trust::FormatError`), `filesystem.hpp` (`trust::Path`/`trust::FilesystemError`/`trust::fs*`). Модель `stdcpp/*.src` переключает C++-имя `@_OPTION_SWITCH_` по `@_TARGET_CPP_STANDARD_`; под стандартом с std-сущностью — строго std (полный ABI).
- **⚠ Срез `std::array`/строка `a[i..j]` — view-тип `std::span<Elem^>` (`std::span<const Elem>`), не элемент:** встроенный шаблон ядра (`%std::span<Elem>`,
  интерфейс — `stdcpp/span.src`, конст-элемент — типовой аргумент `:Elem^`); результат НЕ владеет
  буфером (Rust/Go-семантика), создаётся `trust::seq_slice`. Не путать с `[]`-элементом (тот — `trust::seq_at`).
- **⚠ Одна реализация на builtin-TypeId:** повторное `=` — `-Wbuiltin-override` (дефолт warning); первая
  реализация сохраняется. Зависимостей реализаций компилятор НЕ знает: нужность реализации определяется
  единым provider-gate по факту использования типа. `rational_openssl.src` НЕ грузится через `\\std();`.
- **⚠ API builtin объявляется В `=`-теле модуля (`.src` — единственный источник).** Дескрипторы builtin
  иммутабельны (`BuiltinTypeCore`), поэтому методы идут в per-instance overlay `MethodTable`
  (`addBuiltinMethod`; `reset()` чистит). Ядро хранит только интерфейс, НЕВЫРАЗИМЫЙ в `.src`
  (`Tensor.shape: std::vector<Int64>`: у `std::vector<Elem>` нет поверхностного синтаксиса типа).
- **⚠ Строки — встроенный шаблон ядра `std::basic_string<CharT, Traits, Alloc>`, реализация — модуль `<string>` (`stdcpp/string.src`):**
  объявлен как `<CharT:Chars, Traits = :std::char_traits<:CharT>, Alloc = :std::allocator<:CharT>> basic_string = %std::basic_string<CharT, Traits, Alloc>`
  (дефолты Traits/Alloc — в `.src`, заполняет `getOrCreateNativeTemplateType`). Специализации `std::string`/`std::wstring`/
  `std::u16string`/`std::u32string`/`std::u8string` — seed-имена ядра (C++ ABI точный: `std::basic_string<char,
  std::char_traits<char>, std::allocator<char>>`); класса-обёртки строк нет. TChar-строка — безымянный канонический
  инстанс (`TypeStore::tcharStringType`), адресуется только как `std::basic_string<TChar>`. `TChar`-провайдеры (`str_tchar_*`) задают
  только C++-проекцию символа и грузят общую реализацию. Методы без C++-аналога (`trim`, `chars`, конверсии) — свободные
  хелперы `@trust/string_support.hpp` (`%trust::str_trim`/`str_chars`/`str_toNarrow`/…). `c_str/data` — `@[dependent@]`-view;
  `data^()` const (`const CharT*`) и `data()` non-const (C++17, `CharT*`) — пара (не мутация источника);
  `copy` dest и `allocator::allocate/deallocate` — `T*` (не `const T*`); `char_traits` — статические методы
  `length/compare/eq/lt/find/move/copy/assign` (int_type/pos_type/state_type не выражаются одним CharT);
  `allocator::allocate_at_least`/`std::allocation_result` не объявляются (нет в целевом libstdc++); `std::vector`/`std::array`
  тоже имеют пару `data^()`/`data()`. read-only методы — const, мутирующие — non-const. `[]=` — объявляемый `_appenditem_(s: std::basic_string<:CharT,
  :Traits, :Alloc>) := %append ...`; `s[i]` — `_getitem_(i: Int64): CharT := %seq_at ...` (проверяемый `trust::seq_at`).
  **⚠ Строковые операторы `+`/`*`/`+=`/`*=` — встроенный примитив ТИПА (`Group::kStrings`, НЕ `_add_`/`_mul_`):**
  `+`/`+=` — конкатенация (строго одного семейства), `*`/`*=` — повторение; владелец семантики — `BinaryTyper::typeStringBinary`,
  кодоген — `ExprEmitter::emitStringBinary` (повторение — свободный `@trust/string_support.hpp::str_repeat`). Литералы
  оборачиваются в C++-тип в позиции аргумента оператора/примитива. API: `find/rfind/find_first_of/find_last_of/
  find_first_not_of/find_last_not_of` (позиция или `npos` = `std::basic_string::npos`), `substr(pos)` и `substr(pos,len)`,
  pointer/count-перегрузки `append/assign/insert/replace/compare/find/rfind/find_first_of/find_last_of/find_first_not_of/find_last_not_of`,
  free `to_string`/`to_wstring`/`stoi`/`stol`/`stoll`/`stoul`/`stoull`/`stof`/`stod` (`sto*` для `string` и `wstring`;
  `stold` не выразим — нет `long double`)/`erase`/`erase_if`,
  `trim()` (`%trust::str_trim`), `.chars()` (borrowed итератор, кодовая единица семейства).
- **⚠ `std::vector` — тот же TrustLang-ШАБЛОН-паттерн, что `std::basic_string`:** `stdcpp/vector.src` объявляет
  `<Elem, Alloc = :std::allocator<:Elem>> vector = %std::vector<Elem, Alloc>` — параметр аллокатора + дефолт в `.src`
  (заполняет `getOrCreateNativeTemplateType`; C++-имя/include — из `.src`, [target.facts-owner]/[naming.generic-vs-concrete]);
  каноническое имя встроенного шаблона — `std::vector`; `Vector`/`TVector`/`vector` — `.src`-алиасы. Seed-инстансы (`tensor.shape`)
  создаются КАНОНИЧЕСКИМ 2-аргументным видом (`builtin_core_builder_registration`), иначе 1-арг seed разошёлся бы
  с пользовательским `std::vector<Int64>` после дефолт-филла. `std::array` (`stdcpp/array.src`) аллокатора НЕ имеет
  (`<Elem, N> array = %std::array<Elem, N>`; алиасы `Array`/`TArray`/`array`).

- **⚠ `stdcpp/span.src` — невладеющий view `std::span<Elem>`** (C++20; мутабельный `std::span<Elem>`, read-only `std::span<Elem^>` = `std::span<const Elem>`): единый
  встроенный шаблон ядра (`type::Span`), интерфейс — `<span>`-модуль; строковый view — C++-класс `std::string_view`
  (модуль `<string_view>`, `@[dependent@]` + static_view), без собственных обёрток. Классов-обёрток
  view нет (используется C++ stdlib `std::span`); `@trust/span.hpp` держит только свободные хелперы (`byteSpanOf`,
  `byteSpanOfLiteral`, `stringFromBytes`, `spanFind`); проверка индекса/срез переиспользуют `checkedIndex`/`seq_slice`.
  Байт→строка — `stringFromBytes` (валидация UTF-8).


## Relations

- `types` (критерии встроенности, overlay), `stdlib/core` (доставка единым пакетом), `runtime`
  (рантайм-примитивы), `semantic` (provider-gate — `pipeline`).
