# MEMORY.md

> scope: include/runtime/trust
> role: persistent-memory
> last_reviewed: 2026-12-06
> review_period: 30

## Architecture

Публикуемый каталог контракта представления компонента `runtime`: рантайм-МЕХАНИЗМЫ (носитель универсального значения `Any`,
конвертации, `args`, `assert`, `checked_cast`, `enum`, `io`, `stack_check`, типы контракта). В пакете
доставляются как `trust/*.hpp` и включаются СГЕНЕРИРОВАННЫМ кодом, а не другими компонентами
компилятора. Типы-обёртки (`trusted-cpp`, `trusted-cpp-sync`, `resource`, `outcomes`) в этот каталог
НЕ входят: они лежат в `include/stdlib/core/*.hpp` и публикуются `@stdlib/*.hpp`. Заголовки встроенных
типов и тензора в этот каталог НЕ входят: они лежат рядом со своими `.src` (`stdlib/core/builtin/*.hpp`,
`stdlib/core/*.hpp`).

## Facts and invariants

- **⚠ `variant.hpp`: `trust::Variant<Self, Alts...>` — носитель значения-варианта `:Variant`** (CRTP как
  `trust::Enum`): `Storage value` (std::variant), `make<I>(args...)` — единственный путь создания
  альтернативы, `index()` — активная альтернатива (для `~`/match без RTTI). Bare-альтернативы → `trust::None`.

- **⚠ `enum.hpp`: множество значений `:Enum` ЗАМКНУТО на члены:** `fromName`/`fromValue` при промахе бросают
  `trust::OutcomeMinus` (перехват `{- ... -}`), тихого default нет. `ordinal` — позиция члена (граница `N`
  из типа); имя члена при печати адресуется ПО ПОЗИЦИИ (`kMembers[ordinal].name`): при равных значениях
  членов-алиасов имя — по идентичности члена, а не по первому совпадению значения.

- **⚠ `string_support.hpp` — только primitives/aliases:** класс-шаблон `Str<Elem, Family>` ГЕНЕРИРУЕТСЯ
  из `string.src`; заголовок даёт forward-объявление, using-алиасы фиксированных семейств, `<string>`,
  кодеки и форматтер. Второго определения класса нет. Алиасы и C++-spelling кодогена строятся из ЕДИНОГО
  X-macro перечня `TRUST_STRING_FAMILY_TABLE` (`type_state.hpp`); второй таблицы «семейство → имя» нет.
- **⚠ `any.hpp` — ЕДИНСТВЕННЫЙ владелец носителя универсального значения** (`trust::Any`): именно им
  МАТЕРИАЛИЗУЕТСЯ языковой `:Any` (`builtin/any.src` → `%trust::Any`); `dict.hpp` его НЕ определяет, а
  включает `trust/any.hpp`; `any.hpp` зависит от `stdlib/builtin/rational.hpp` (Rational/BigInteger —
  ветки быстрого пути variant). `std::any` — лишь ВЕТКА ХРАНЕНИЯ носителя, не идентичность `:Any`.

- **⚠ Идентичность встроенных типов на границе рантайма — ОДИН канонический `TypeKind`:**
  `type_state.hpp::makeBuiltinTypeKind` (+ `TypeClass`, коды семейств) повторяет layout компиляторной
  seed-регистрации, включая `BuiltinFlag`/`TypeClass`. Runtime-конструкторы (`args.hpp`, `range.hpp`,
  `Any{}`) используют его, а НЕ `makeGroupTypeKind`: иначе compiler-тег и runtime-тег одного типа расходятся
  и `~` на значении из `args`/`range` даёт ложный отрицательный результат.
- **⚠ `type_state.hpp` — ЕДИНСТВЕННОЕ определение `TypeId`/`QualType`/`TypeKind`** (общий контракт
  представления: компилятор и сгенерированный код обязаны видеть одну раскладку); `types/typekind.hpp`
  только включает его.
- **⚠ Контракт представления версионируется вместе с компилятором (R48/E14):** отдельного номера версии нет;
  ресурсные пакеты тулчейна несут `[build].toolchain`, и его несовпадение с текущим компилятором —
  ошибка `package` (смешанная установка). Сгенерированные артефакты/кеши действительны только для
  создавшего их компилятора; межверсионной совместимости нет.
- Заголовки не вшиваются в `trust-runtime.so`/`.a`: доставляются пакетом `share/trust/stdlib.trust`.
  `include/runtime` попадает в include-путь ТОЛЬКО при компиляции самой runtime-библиотеки.
- **⚠ `~` на `:Any`** (носитель `trust::Any`): при конструировании носитель получает ТОЧНЫЙ trust-тег
  значения (кодоген эмитит `Any{QualType, значение}` во всех позициях стирания — переменная/присваивание/
  аргумент/возврат/элемент словаря), и `~` идёт по НЕМУ тем же отношением, что статическая проверка
  (`isSubtypeOf`: равенство, ширина внутри числовой группы, базы record через дескрипторы) — RTTI/`typeid`
  не используется. Стёртый тег (`Group::kAny`: trust-тип значения не зафиксирован, например значение из
  внешнего кода) — прежний динамический путь: `toAny()` + `anyTypeMatches<T>` (`typeid`), подтип —
  `nominalMatches(value, TypeId)`. Точка входа — `anyTypeMatches(value, TypeId)` (C++-имя нужно только
  стёртой ветке). `~ :Any` («значение присутствует») — метод носителя `hasValue()`.
  **⚠ `runtime_type_detail::dataOf` — маска ДО сдвига** (как `typeDataOf`): при обратном порядке байт Data
  теряется и любая пара одной числовой группы считалась бы подтипом.
- **⚠ Строковые предикаты `Any` — группа + код семейства:** `isString()` = `Group::kStrings`;
  `isStringFamily(code)` сверяет `data()` с кодом семейства: `StrChar`=1, `StrChar8`=2, `StrChar16`=3,
  `StrChar32`=4, `StrWChar`=5, `StrTChar`=6 (коды — контракт представления; ОДИН источник —
  `type_state.hpp` `kStringFamily*` + `TRUST_STRING_FAMILY_TABLE`, из которого строится и C++-spelling
  кодогена).
  Быстрая ветка `store()` — по паре (группа, код): `std::string`/`std::u8string`/`std::u16string`/
  `std::u32string`/`std::wstring`; код 6 принимают три широких базовые строки (проекция `TChar` выбирается
  программой), производные генерируемые классы обобщаются до базовой строки. Текст любого семейства для
  display/parse даёт ЕДИНЫЙ `detail::anyUtf8Text` (StrChar — байты как есть, прочие — через кодек); диспетчер
  строковых значений внутри `std::any` — ЕДИНЫЙ `detail::anyTextOf`. Непредставимое/пустое значение в
  `typedToInt64`/`typedToDouble`/`typedToStr`/`typedValueToString` — `std::runtime_error` (не 0/0.0/"").
- **⚠ Unicode-кодеки — ЕДИНСТВЕННЫЙ рантайм-примитив (`unicode.hpp`):** любая конверсия строк идёт через
  кодовые точки (`decode` → `encode`); функции — шаблоны по `basic_string_view<CharT>`, self-конверсия —
  копия без перекодировки. Второго (прямого) разбора нет. Контракт СТРОГИЙ: невалидная
  последовательность (обрыв/overlong/суррогат/> U+10FFFF) → `std::runtime_error`, без подмены U+FFFD.
  Кодеки вызываются ТОЛЬКО в точке явной конверсии/вывода: хранение значения (в т.ч. в `Any`) ничего не
  перекодирует. Кодек компилятора (`utils/strings/strings_utf8.hpp`) — другая граница поставки (не дубль).
  `io.hpp` добавляет перегрузку `trust__print__` для `std::wformat_string`: широкий результат
  перекодируется в UTF-8 кодеком перед выводом в char-поток.
- **⚠ Name-index:** регистрация дескриптора с повторяющимся непустым именем — явная ошибка
  (`duplicate runtime type name`); имя — каноническое namespace-qualified, не короткое.
- **⚠ `runtimeTypeInfoOf(typeid)` — дескриптор ДИНАМИЧЕСКОГО типа, отсутствие — явная ошибка**
  (throw, не nullptr/false): дескриптор обязан быть сгенерирован (нужда `RuntimeMetadataNeed::kDescriptor`,
  которую у `:$0` ставит `type_check_metadata.hpp`). `RuntimeTypeInfo::operator==`/`!=` — по identity
  (`.type`), не по адресу.

- **⚠ `span.hpp` — невладеющие view/курсор над `(ptr,size)`: единый шаблон `Span<Elem>`** с алиасами
  `StrSpan`(`char`)/`ByteSpan`(`uint8_t`) и `StrCursor`. Проверка индекса — общий `trust::checkedIndex`
  (тот же, что `seq_at`), срез — `trust::seq_slice` (логика границ не дублируется); `_getitem_` типа —
  `operator[]` (`checkedIndex`, отрицательный индекс от конца). Заменяет запрещённую арифметику указателей
  (`ptr+n` → `sub(n)`/`advance(n)`). Конверсии — свободные функции, объявляются в `span.src` привязками
  `%trust::<name>` (без EMBED); байт→строка — с явной валидацией UTF-8 (`trust::unicode`).

## Decisions

## Relations

- `types` (модель типов читает `type_state.hpp`), `stdlib` (пакет доставки), `runtime` (реализации
  `rational`/`big_integer`/`tensor`).
