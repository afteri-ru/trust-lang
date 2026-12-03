# MEMORY.md

> scope: include/stdlib/core/builtin
> role: persistent-memory
> last_reviewed: 2026-12-06
> review_period: 30

## Architecture

Реализации предобъявленных встроенных типов на самом TrustLang (`string`, `rational` — дефолт GMP,
`rational_openssl` — альтернатива, `dict`, `array`, `range`, `vector`, `complex`) и их C++-заголовки.
API типов (имена, сигнатуры, привязки `name(...) := %member ...;`) объявляется ЗДЕСЬ; ядро `types` несёт
только identity/группу и невыразимый в `.src` минимум (`Tensor.shape`). Default-реализации грузит `\std();`.

## Facts and invariants

- **⚠ Встроенный тип — предобъявление + отдельная реализация:** здесь реализация оператором `=`
  (НЕ создаёт новый тип); `::=` создаёт новый тип и для встроенного имени запрещён.
- **⚠ `Dict` `[]` — НАЗВАННОЕ исключение единого оператора `_getitem_`:** элемент гетерогенный
  (носитель `Any`), типизация — `ContainerTyper::dictFieldTypeOf`, эмиссия — `.at(key).getAs<Cpp>()`
  (`member_emit.cpp`); статически объявить возвращаемый тип оператора нельзя. Индексация — спецпуть
  (`resolveDictAccess`/`emitDictElementAccess`), не через `_getitem_`.
- **⚠ Срез Array/Str `a[i..j]` — view-тип `SeqView<Elem>`, не элемент:** объявлен в `builtin/sequence_view.src`
  как native-шаблон (`%trust::SeqView<Elem>`); результат НЕ владеет буфером (Rust/Go-семантика), создаётся
  `trust::seq_slice`. Не путать с `[]`-элементом (тот — `trust::seq_at`).
- **⚠ Одна реализация на builtin-TypeId:** повторное `=` — `-Wbuiltin-override` (дефолт warning); первая
  реализация сохраняется. Зависимостей реализаций компилятор НЕ знает: нужность реализации определяется
  единым provider-gate по факту использования типа. `rational_openssl.src` НЕ грузится через `\std();`.
- **⚠ API builtin объявляется В `=`-теле модуля (`.src` — единственный источник).** Дескрипторы builtin
  иммутабельны (`BuiltinTypeCore`), поэтому методы идут в per-instance overlay `MethodTable`
  (`addBuiltinMethod`; `reset()` чистит). Ядро хранит только интерфейс, НЕВЫРАЗИМЫЙ в `.src`
  (`Tensor.shape: Vector<Int64>`: у `Vector<Elem>` нет поверхностного синтаксиса типа).
- **⚠ Строки — ЕДИНЫЙ TrustLang-шаблон `Str<Elem>`** (`string.src`): реализация одна (C++-класс-шаблон
  генерируется из неё); `StrChar`… — seed-имена инстансов семейств, `TChar`-провайдеры задают только
  C++-проекцию символа и грузят общую реализацию. Внешнего `string.hpp` нет. `c_str/data` —
  `@[dependent]`-view (`ptr<const Element>`); конверсии (`toNarrow/toWide/toUtf8/toUtf16/toUtf32`) —
  единый кодек `@trust/unicode.hpp`, self-конверсия — копия без перекодировки. Read-only методы
  (`size^`, `at^`, `find^`, …) — const, мутирующие (`clear`, `append`, `insert`, …) — non-const.
  **⚠ `[]=` строковый append — по группе `kStrings`:** принимает значение ТОГО ЖЕ семейства; кодоген
  эмитит `.append(rhs)` для любого семейства.
  **⚠ `chars()` — read-only (`chars^`, const), элемент — КОДОВАЯ ЕДИНИЦА семейства (не Unicode-скаляр);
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

- **⚠ `span.src` — невладеющие view/курсор** (`StrSpan`/`ByteSpan` — алиасы `Span<char>`/`Span<Byte>`,
  `StrCursor`): держит `span.hpp`; конверсии — свободные функции с привязками `%trust::<name>` (без EMBED);
  проверка индекса/срез переиспользуют `checkedIndex`/`seq_slice`. Байт→строка — валидация UTF-8.

## Relations

- `types` (критерии встроенности, overlay), `stdlib/core` (доставка единым пакетом), `runtime`
  (рантайм-примитивы), `semantic` (provider-gate — `pipeline`).
