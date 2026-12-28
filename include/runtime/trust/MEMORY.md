# MEMORY.md

> scope: include/runtime/trust
> role: persistent-memory
> last_reviewed: 2026-12-29
> review_period: 30

## Architecture

Публикуемый каталог контракта представления компонента `runtime`: рантайм-МЕХАНИЗМЫ (носитель универсального значения `Any`,
конвертации, `args`, `assert`, `checked_cast`, `enum`, `io`, `stack_check`, типы контракта). В пакете
доставляются как `trust/*.hpp` и включаются СГЕНЕРИРОВАННЫМ кодом, а не другими компонентами
компилятора. Типы-обёртки (`trusted-cpp`, `trusted-cpp-sync`, `resource`) в этот каталог
НЕ входят: они лежат в `include/stdlib/core/*.hpp` и публикуются `@stdlib/*.hpp`. Заголовки встроенных
типов и тензора в этот каталог НЕ входят: они лежат рядом со своими `.src` (`stdlib/core/builtin/*.hpp`,
`stdlib/core/*.hpp`).

## Facts and invariants

- **⚠ `kTemplateFlag` (TypeKind, бит 27) — часть контракта представления:** ортогональный `Group` признак
  «тип является объявлением/инстансом шаблона» (`templateOf`/`templateArguments`). Строковый `TypeKind`
  (`kStringTypeKind`) и нативные шаблоны несут этот бит; компилятор и рантайм обязаны видеть один бит,
  иначе `~ :std::string` на `:Any` не сходится (эмитируемый тег ≠ runtime-константа).

- **⚠ Поле RefType (биты 16–19) — только виды ссылки (коды 1–7: shared/weak/unique/ptr/mptr/ref/rref);**
  `0` — вида ссылки нет (тип-значение), коды 8–15 недопустимы (компилятор: `typeRefOf` → `FAULT`).
  Часть контракта представления ([representation.versioned-with-compiler]): снятие кодов — изменение раскладки.

- **⚠ `variant.hpp`: `trust::Variant<Self, Alts...>` — носитель значения-варианта `:Variant`** (CRTP как
  `trust::Enum`): `Storage value` (std::variant), `make<I>(args...)` — единственный путь создания
  альтернативы, `index()` — активная альтернатива (для `~`/match без RTTI). Bare-альтернативы → `trust::None`.

- **⚠ `enum.hpp`: целочисленный `Value` даёт неявное `constexpr operator Value()`** (SFINAE по
  `std::is_integral`) — иначе член enum не годен как константная метка `case Enum::MEMBER:`; для
  нелитеральных `Value` (строки/Rational) оператора нет.
- **⚠ `enum.hpp`: носитель `Wrapped`-`:Enum` (НЕЦЕЛЫЙ тип значений: Bool/строки/Rational/Any):** целочисленные `:Enum` (CPlain) эмитятся обычным C++ `enum`; их helpers — однострочные обёртки, делегирующие в общие примитивы этого заголовка (`enumCount`/`enumFromName`/`enumFromValue`/`enumNameOf` по таблице `trust::EnumMember`; поиск/сравнение — ЕДИН расчёт `enumMemberIndexByName/ByValue`, общий с `trust::Enum`). Для `Wrapped` множество значений ЗАМКНУТО на члены: `fromName`/`fromValue` при промахе бросают `std::runtime_error` (перехват `{| ... |}`), тихого default нет; `ordinal` — позиция члена (граница `N` из типа), имя при печати адресуется ПО ПОЗИЦИИ (`kMembers[ordinal].name`): при равных значениях алиасов имя — по идентичности члена, а не по первому совпадению значения.

- **⚠ `string_support.hpp` — СВОБОДНЫЕ рантайм-примитивы строк (класс строки = `std::basic_string`):**
  C++-класса-обёртки нет; заголовок включает `<string>` и даёт свободные хелперы `str_repeat`/`str_trim`/`str_chars`/
  `str_toNarrow`/`str_toUtf8`/`str_toUtf16`/`str_toUtf32`/`str_toWide` (методы `<string>`-шаблона привязаны к ним
  через `%trust::…`). `std::hash`/`std::formatter` для строк не специализируются — std даёт их для `std::basic_string`.
  `chars()` — свободный хелпер (forward-объявленный `IteratorCore`, инстанс — при вызове). C++-спеллинги
  семейств — `TRUST_STRING_FAMILY_TABLE` (`type_state.hpp`; коды семейств — контракт представления).
- **⚠ Целевой C++ floor рантайм-заголовков — C++11 там, где это возможно ([target.executability]):** `compat.hpp` даёт
  C++11-совместимые метапрограммные алиасы (`trust::enable_if_t`/`conditional_t`/`decay_t`/`remove_*_t`/
  `void_t` через `typename ...::type`); пользоваться ими вместо `std::*_t` (C++14). Двойной путь
  `#if __cplusplus` — для мест, где старшая форма даёт более простой код (concepts/SFINAE); старшие
  возможности — ОТДЕЛЬНЫМИ перегрузками под гейтом, не в базовом пути. Понижены до c++11 (двойной путь):
  `type_state.hpp`, `unicode.hpp`, `assert.hpp`, `enum.hpp`, `stack_check.hpp`,
  `string_support.hpp`, `runtime_help.hpp`, а также **`any.hpp`/`dict.hpp`** (базовый словарь `Dict` и
  носитель `:Any` компилируются под c++11 без std::variant/std::any/string_view). Под c++11 доступны
  только встроенные типы, стандартные для этой версии (числа/bool/строки/Complex/вложенный Dict);
  `Rational`/`BigInteger` (`rational.hpp`/`big_integer.hpp` — string_view/`make_unique`), `format_support.hpp`/
  `print_arg.hpp` (std::format), `any_convert.hpp`/`type_info.hpp`/`meta_info.hpp` (string_view/`if constexpr`),
  `tensor.hpp`/`thread.hpp`/`trusted-cpp*.hpp` — C++17+. Требование стандарта объявляется ПО-ТИПУ в `.src`
  (`@[cpp_std@]`), а не глобально драйвером.

- **⚠ Носитель `Any` — двойное представление по стандарту ([fact.owner]/[target.executability]):** под c++17 `Any::storage` —
  `std::variant<...,std::any>` (быстрая ветка + стёртая); под c++11 — `std::unique_ptr<detail::AnyCell>`
  (type-erased ячейка `detail::AnyCellOf<T>` с виртуальными clone()/type(); копия `Any` — глубокая).
  Единый доступ — `Any::getIf<T>()` (c++17 std::get_if, c++11 typeid) и `Any::isUnset()`; `store()`
  категоризует значение (`detail::ValCatOf<T>` + `storeByCat`) с тем же обобщением, что и c++17 `if constexpr`.
  `toAny()`/`anyTextOf`/`anyToX(const std::any&)` — только c++17 (нет std::any в c++11). Оба представления
  дают ИДЕНТИЧНЫЙ наблюдаемый контракт (проверено: c++11 и c++17 Dict-программа печатает одинаково;
  lit-тесты `e2e/minimal_cpp11.src`, `e2e/dict_cpp11.src`).

- **⚠ `runtime_help.hpp` вынесен из `args.hpp` ([target.executability]):** `printRuntimeHelp()` (справка `--trust:`) НЕ
  зависит от Dict/Any/string_view, поэтому живёт в лёгком заголовке; main-обёртка БЕЗ аргументов включает
  его и НЕ тянет `args.hpp`→`dict.hpp`→`any.hpp` (std::any/std::variant, C++17). Программа без разбора
  аргументов компилируется под c++11 (тест `test/lit/pipeline/e2e/minimal_cpp11.src`). `args.hpp` включает
  `runtime_help.hpp` и держит `parseArgs`/`applySystemOptions`/`ParsedArgs` (Dict — C++17).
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
- **⚠ Контракт представления версионируется вместе с компилятором ([representation.versioned-with-compiler]/[runtime.single-type-identity]):** отдельного номера версии нет;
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
  внешнего кода) — динамический путь: `toAny()` + `anyTypeMatches<T>` (`typeid`), подтип —
  `nominalMatches(value, TypeId)`. Точка входа — `anyTypeMatches(value, TypeId)` (C++-имя нужно только
  стёртой ветке). `~ :Any` («значение присутствует») — метод носителя `hasValue()`.
  Нечисловой записанный тег без runtime-дескриптора (например, `shared<Box>` против `Box`) — это
  несовпадение тега (`false`), а не ошибка (`anyTagMatchesType` проверяет дескриптор до `runtimeSubtype`;
  сам `runtimeSubtype` для номинала без дескриптора остаётся ошибкой вызова).
  **⚠ `runtime_type_detail::dataOf` — маска ДО сдвига** (как `typeDataOf`): при обратном порядке байт Data
  теряется и любая пара одной числовой группы считалась бы подтипом.
- **⚠ Строковые предикаты `Any` — группа + код семейства:** `isString()` = `Group::kStrings`;
  `isStringFamily(code)` сверяет `data()` с кодом семейства: `std::string`=1, `std::u8string`=2, `std::u16string`=3,
  `std::u32string`=4, `std::wstring`=5, `std::basic_string<TChar>`=6 (коды — контракт представления; ОДИН источник —
  `type_state.hpp` `kStringFamily*` + `TRUST_STRING_FAMILY_TABLE`, из которого строится и C++-spelling
  кодогена).
  Быстрая ветка `store()` — по паре (группа, код): `std::string`/`std::u8string`/`std::u16string`/
  `std::u32string`/`std::wstring`; код 6 принимают три широких базовые строки (проекция `TChar` выбирается
  программой), производные генерируемые классы обобщаются до базовой строки. Текст любого семейства для
  display/parse даёт ЕДИНЫЙ `detail::anyUtf8Text` (std::string — байты как есть, прочие — через кодек); диспетчер
  строковых значений внутри `std::any` — ЕДИНЫЙ `detail::anyTextOf`. Непредставимое/пустое значение в
  `typedToInt64`/`typedToDouble`/`typedToStr`/`typedValueToString` — `std::runtime_error` (не 0/0.0/"").
- **⚠ Unicode-кодеки — ЕДИНСТВЕННЫЙ рантайм-примитив (`unicode.hpp`):** любая конверсия строк идёт через
  кодовые точки (`decode` → `encode`); БАЗОВЫЙ API — по `(const CharT*, size_t)` (C++11; диспетчеризация
  ПЕРЕГРУЗКОЙ по типу элемента), `std::basic_string`/C-строка — форвардеры; `std::basic_string_view<CharT>`
  — ОТДЕЛЬНЫЕ перегрузки под `#if __cplusplus >= 201703L`; self-конверсия — копия без перекодировки. Второго
  (прямого) разбора нет. Контракт СТРОГИЙ: невалидная
  последовательность (обрыв/overlong/суррогат/> U+10FFFF) → `std::runtime_error`, без подмены U+FFFD.
  Кодеки вызываются ТОЛЬКО в точке явной конверсии/вывода: хранение значения (в т.ч. в `Any`) ничего не
  перекодирует. Кодек компилятора (`utils/strings/strings_utf8.hpp`) — другая граница поставки (не дубль).
  `io.hpp` добавляет перегрузку `trust__print__` для `std::wformat_string`: широкий результат
  перекодируется в UTF-8 кодеком перед выводом в char-поток.
- **⚠ `io.hpp::readFile(path)` — чтение файла целиком:** бинарно, без перекодировки; недоступный/
  нечитаемый файл — `std::runtime_error` (тихого fallback на пустую строку нет). Символ `trust::readFile`
  предоставляет trust-runtime (`src/utils/io/io.cpp`); потребитель — сгенерированный DFA-лексер.
  **Стримовые I/O-примитивы (P-04):** `readLine(std::istream&)` (строка до '\n'), `readAll(std::istream&)`
  (остаток потока), `writeStream(std::ostream&, std::string const&)` — все при ошибке/EOF бросают
  `std::runtime_error` (без тихого «пусто»); бэкенды свободных функций `fstream.getline/readAll/write`.
- **⚠ Name-index:** регистрация дескриптора с повторяющимся непустым именем — явная ошибка
  (`duplicate runtime type name`); имя — каноническое namespace-qualified, не короткое.
- **⚠ `runtimeTypeInfoOf(typeid)` — дескриптор ДИНАМИЧЕСКОГО типа, отсутствие — явная ошибка**
  (throw, не nullptr/false): дескриптор обязан быть сгенерирован (нужда `RuntimeMetadataNeed::kDescriptor`,
  которую у `:$0` ставит `type_check_metadata.hpp`). `RuntimeTypeInfo::operator==`/`!=` — по identity
  (`.type`), не по адресу.

- **⚠ `span.hpp` — trust-хелперы `std::span` (C++20; без класса-обёртки):** `byteSpanOfPtr`/`byteSpanOfLiteral`
  (`const char*`+len → `std::span<const std::uint8_t>`), `stringFromBytes` (байтовый span → `std::string` с ЯВНОЙ
  валидацией UTF-8, `trust::unicode`), `spanFind` (поиск подпоследовательности, индекс или -1; C++ `<span>` не имеет find), `spanToVector` (view → владеющий `std::vector`).
  Класс `std::span<Elem>` — C++ stdlib (ABI; мутабельный; read-only-срез — `std::span<Elem^>` = `std::span<const Elem>`);
  проверка индекса — общий `trust::checkedIndex` (тот же, что `seq_at`), срез — `trust::seq_slice` (`std::span<const Elem>`; логика границ не дублируется); `_getitem_` типа привязан к
  проверяемому `%seq_at` (`stdcpp/span.src`) — `sp[i]` эмитится как `trust::seq_at(sp, i)` (отрицательный индекс от конца,
  выход — `std::out_of_range`), без ложного «index-unchecked».

- **⚠ `format_runtime.hpp`:** `formatPrintf` (printf с проверкой типов, C++17) и `formatDynamic`
  (runtime format-строка `std::format`, C++20) — см. `include/runtime/MEMORY.md`. Печать строкового значения
  любого семейства идёт через `trust::printArg` → обёртку `StringPrint` (`format_support.hpp`), форматтер которой
  перекодирует текст в кодировку контекста (char → UTF-8, wchar_t → wide).

## Relations

- `types` (модель типов читает `type_state.hpp`), `stdlib` (пакет доставки), `runtime` (реализации
  `rational`/`big_integer`/`tensor`).
