# MEMORY.md

> scope: include/stdlib/core/builtin
> role: persistent-memory
> last_reviewed: 2026-12-19
> review_period: 30

## Architecture

Реализации предобъявленных встроенных типов на самом TrustLang (`string`, `rational` — дефолт GMP,
`rational_openssl` — альтернатива, `dict`, `array`, `range`, `vector`, `complex`) и их C++-заголовки.
Интерфейс BigInteger/Rational объявлен ОДИН раз template-ами `TBigInteger`/`TRational` в `bignum.src`;
конкретные типы инстанцируются из них через adoption (см. Facts).
API типов (имена, сигнатуры, привязки `name(...) := %member ...;`) объявляется ЗДЕСЬ; ядро `types` несёт
только identity/группу и невыразимый в `.src` минимум (`Tensor.shape`). Default-реализации грузит `\std();`.

## Facts and invariants

- **⚠ BigInteger/Rational — единый интерфейс-шаблон + adoption:** `bignum.src` объявляет
  `TBigInteger`/`TRational` (форвард-методы `:= ...`; C++-имя члена = trust-имени); бэкенд задаёт
  C++-НОСИТЕЛЬ алиасом нативного класса (`BigIntegerGmp ::- %trust::BigInteger { };`,
  `BigIntegerOssl ::- %openssl::BigInteger { };`) и определяет КОНКРЕТНЫЙ тип как adoption
  (`BigInteger ::- TBigInteger<:BigIntegerGmp> { };`). identity builtin (TypeId/Group/Data) НЕ меняется;
  adoption НЕ эмитит C++-класс — переносит члены инстанса (T→SELF=builtin) в overlay builtin + делегаты,
  а C++-имя/include/libs берёт из типа-носителя. Соглашение имён: шаблон-определение — префикс `T`
  (`TBigInteger`/`TRational`), конкретный тип — без `T` (`BigInteger`/`Rational`). `display` возвращает
  StrChar, поэтому `bignum.src` грузит `\builtin\string();`.
- **⚠ `Optional<T>` — единый native-шаблон** (`optional.src`: `<T> Optional = %std::optional<T>` + [naming.generic-vs-concrete]-алиасы
  `:TOptional`/`:optional`); доступ: `has_value()`/`value()`/`value_or(def)` (нативные) и `*opt` (проверенное
  снятие — владелец `typer/ref_typer`). Короткая форма ссылки в аргументе — `Optional<&*T>` (грамматика
  `template_arg: ptr type_ref_core`); голый `Optional` как условие — ошибка. Детали семантики — `semantic/MEMORY.md`.
- **⚠ Встроенный тип — предобъявление + отдельная реализация:** здесь реализация оператором `=`
  (НЕ создаёт новый тип); `::=` создаёт новый тип и для встроенного имени запрещён.
- **⚠ `Dict` `[]` — НАЗВАННОЕ исключение единого оператора `_getitem_`:** элемент гетерогенный
  (носитель `Any`), типизация — `ContainerTyper::dictFieldTypeOf`, эмиссия — `.at(key).getAs<Cpp>()`
  (`member_emit.cpp`); статически объявить возвращаемый тип оператора нельзя. Индексация — спецпуть
  (`resolveDictAccess`/`emitDictElementAccess`), не через `_getitem_`.
- **⚠ Срез Array/Str `a[i..j]` — view-тип `SeqView<Elem>`, не элемент:** объявлен в `builtin/sequence_view.src`
  как native-шаблон (`%trust::TSeqView<Elem>`); результат НЕ владеет буфером (Rust/Go-семантика), создаётся
  `trust::seq_slice`. Не путать с `[]`-элементом (тот — `trust::seq_at`).
- **⚠ Одна реализация на builtin-TypeId:** повторное `=` — `-Wbuiltin-override` (дефолт warning); первая
  реализация сохраняется. Зависимостей реализаций компилятор НЕ знает: нужность реализации определяется
  единым provider-gate по факту использования типа. `rational_openssl.src` НЕ грузится через `\std();`.
- **⚠ API builtin объявляется В `=`-теле модуля (`.src` — единственный источник).** Дескрипторы builtin
  иммутабельны (`BuiltinTypeCore`), поэтому методы идут в per-instance overlay `MethodTable`
  (`addBuiltinMethod`; `reset()` чистит). Ядро хранит только интерфейс, НЕВЫРАЗИМЫЙ в `.src`
  (`Tensor.shape: Vector<Int64>`: у `Vector<Elem>` нет поверхностного синтаксиса типа).
- **⚠ Строки — ЕДИНЫЙ TrustLang-шаблон `Str<Elem, Alloc>`** (`string.src`): объявлен как
  `<Elem, Alloc = :allocator<:Elem>> Str = %trust::TString<Elem, Alloc>` — ДЕФОЛТ аллокатора объявлен в `.src`
  (не в компиляторе; заполняет единая точка `getOrCreateNativeTemplateType`). Реализация одна — ЧИСТЫЙ ИМПОРТ
  C++-шаблона `trust::TString<Elem, Alloc>` (класс в `@trust/string_support.hpp`; без генерации, без EMBED-тел);
  `StrChar`… — seed-имена инстансов семейств, `TChar`-провайдеры задают только
  C++-проекцию символа и грузят общую реализацию. Внешнего `string.hpp` нет. `c_str/data` —
  `@[dependent@]`-view (`ptr<const Element>`); конверсии (`toNarrow/toWide/toUtf8/toUtf16/toUtf32`) —
  единый кодек `@trust/unicode.hpp`, self-конверсия — копия без перекодировки. Read-only методы
  (`size^`, `at^`, `find^`, …) — const, мутирующие (`clear`, `append`, `insert`, …) — non-const.
  **⚠ `[]=` (append) — ОБЪЯВЛЯЕМЫЙ оператор `_appenditem_`:** `string.src` объявляет
  `_appenditem_(s: Str<:Elem>) := %append ...;` (`vector.src` — `%push_back`); семантика разрешает
  оператор (`[]=`→`_appenditem_`, как `[]`→`_getitem_`), кодоген эмитит member-вызов по привязке
  объявления ([target.facts-owner]) — выбора по виду контейнера в кодогене НЕТ. Принимает значение ТОГО ЖЕ семейства
  (семейство проверяет объявленный оператор). Dict — названное исключение (позиционный элемент как
  `Any` с пустым именем; spread `d []= ... d2` → `extend`).
  **⚠ `.chars()` — read-only (`chars^`, const), элемент — КОДОВАЯ ЕДИНИЦА семейства (не Unicode-скаляр);
  `s[i]` — чтение элемента объявленным `_getitem_(i: Int64): Elem := %seq_at ...;` (проверяемый
  доступ `trust::seq_at`: отрицательный индекс от конца + проверка границ, как `Array`), а `[]=` остаётся
  append.** `Str`/`Array` объявляют `_getitem_` в `=`-теле (общий оператор индексации; форма
  C++-доступа — free-function `trust::seq_at`).
  **⚠ Строковые операторы `+`/`*`/`+=`/`*=` — встроенный примитив ТИПА, НЕ пользовательский `_add_`/`_mul_`:**
  `+`/`+=` — конкатенация (строго одного семейства), `*`/`*=` — повторение (строка × целое, порядок любой).
  Владелец семантики — `BinaryTyper::typeStringBinary`; кодоген — `ExprEmitter::emitStringBinary` (повторение —
  рантайм-примитив `@trust/string_support.hpp::str_repeat`). Строковые ЛИТЕРАЛЫ оборачиваются в свой
  C++-тип в позиции аргумента оператора/примитива (иначе `"-" + "-"` — арифметика указателей,
  `str_repeat("-", n)` — вывод `char[N]`).
Строковый API также: `find/rfind/find_first_of/find_last_of/find_first_not_of/find_last_not_of`
  (позиция или `npos`, `UInt64`; привязки прямые `%find`/…, `@::npos` унаследован от `std::basic_string::npos`),
  `substr(pos)` (перегрузка по арности с `substr(pos,len)`),
  `trim()` (EMBED `find_last_not_of`/`substr`, тот же ASCII-набор, что `trust::Span::trim`).
- **⚠ `:Vector` — тот же TrustLang-ШАБЛОН-паттерн, что `Str`:** `vector.src` объявляет
  `<Elem, Alloc = :allocator<:Elem>> Vector = %std::vector<Elem, Alloc>` — параметр аллокатора + дефолт в `.src`
  (заполняет `getOrCreateNativeTemplateType`; C++-имя/include — из `.src`, [target.facts-owner]/[naming.generic-vs-concrete]). Seed-инстансы (`tensor.shape`)
  создаются КАНОНИЧЕСКИМ 2-аргументным видом (`builtin_core_builder_registration`), иначе 1-арг seed разошёлся бы
  с пользовательским `Vector<Int64>` после дефолт-филла. `:Array` (`std::array`) аллокатора НЕ имеет.

- **⚠ `span.src` — невладеющие view/курсор** (`StrSpan`/`ByteSpan` — алиасы `Span<char>`/`Span<Byte>`,
  `StrCursor`): держит `span.hpp`; конверсии — свободные функции с привязками `%trust::<name>` (без EMBED);
  проверка индекса/срез переиспользуют `checkedIndex`/`seq_slice`. `Span::find` возвращает `std::size_t`
  (позиция или `Span::npos`); `StrSpan`/`ByteSpan` объявляют `@::npos: UInt64`. Байт→строка — валидация UTF-8
  (C++17-кодек; `toStrCharFrom` → `@[cpp_std("c++17")@]`).

## Relations

- `types` (критерии встроенности, overlay), `stdlib/core` (доставка единым пакетом), `runtime`
  (рантайм-примитивы), `semantic` (provider-gate — `pipeline`).
