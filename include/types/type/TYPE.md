# Система типов TrustLang

*TrustLang* имеет закрытую систему типов. Пользовательские типы данных создаются как экземпляры существующих групп, регистрируемые в TypeSystem.

Система типов построена по иерархическому принципу с трёхуровневой структурой: **Категория → Группа → Конкретный тип**.

- **Категория** - самое общее семейство типов (Arithmetics, Strings, Containers, Callable и т.д.). Категория определяет допустимые операции с типами.
- **Группа** - детализация внутри категории (Integers, Unsigned, Numbers, Function, Closure и т.д.). Автоматическое приведение (promotion) существует только внутри числовых групп; для `kChars`/`kStrings` допустимо ТОЛЬКО равенство семейства.
- **Конкретный тип** - конкретный тип данных (Int8, Int64, Float64, StrChar, DenseTensor и т.д.).

Типы разделяются на два класса:

- **Встроенные** - закодированы в TypeKind (Data≠0). Integers, Unsigned, Numbers, BFloat, Complex, ArbitraryPrecision, Logical, Void, Chars (`Char`/`Char8`/`Char16`/`Char32`/`WChar`/`TChar`), Strings (`Str<Elem>`: `Str<Char>`…`Str<TChar>`; плоские `StrChar`… — seed-имена).
- **Реестровые** - хранятся в TypeSystem (Data=0). Tensors, Containers, Structured, Callable, Classes, Ranges, Iterators, DateTime, Async, Sync, Exceptions, Native. Конкретные экземпляры создаются при инициализации.

Корень всех типов - `:Any` (Group::kAny, Data=0). Кроме этого есть два служебных типа:

- `:Void` (Group::kVoid, Data=1) - отсутствие типа
- `:None` (Group::kVoid, Data=2) - неинициализированное значение

## Базовая иерархия типов

```
:Any
 ├- :Void                                            - отсутствие типа
 ├- :None                                            - неинициализированное значение
 │
 ├- :Arithmetics                                     - арифметические типы
 │   ├- :Logical            →  :Bool
 │   ├- :Integers           →  :Int8 → :Int16 → :Int32 → :Int64
 │   ├- :Unsigned           →  :UInt8 → :UInt16 → :UInt32 → :UInt64
 │   │                        (:Byte) (:Word) (:DWord) (:DDWord)
 │   ├- :Numbers            →  :Float16 → :Float32 → :Float64
 │   │                                    (:Single)  (:Double)
 │   ├- :BFloat             →  :BFloat16
 │   ├- :Complex            →  :Complex32 → :Complex64
 │   └- :ArbitraryPrecision →  :BigInteger, :Rational  (Rational построен на BigInteger)
 │
 ├- :Chars                                            - символьные типы (элементы строк, НЕ числа)
 │   ├- :Char                - C++ char        (Data=1)
 │   ├- :Char8               - C++ char8_t     (Data=2)
 │   ├- :Char16              - C++ char16_t    (Data=3)
 │   ├- :Char32              - C++ char32_t    (Data=4)
 │   ├- :WChar               - C++ wchar_t     (Data=5)   (:SysChar - алиас)
 │   └- :TChar               - C++-тип выбирает программа (Data=6)
 │
 ├- :Strings                                         - строковые типы (`Str<Elem>` — единый шаблон)
 │   ├- :Str<:Char>          - std::string   (Data=1)  (:StrChar)
 │   ├- :Str<:Char8>         - std::u8string (Data=2)  (:StrChar8)
 │   ├- :Str<:Char16>        - std::u16string(Data=3)  (:StrChar16)
 │   ├- :Str<:Char32>        - std::u32string(Data=4)  (:StrChar32)
 │   ├- :Str<:WChar>         - std::wstring  (Data=5)  (:StrWChar, :StrSysChar — алиас)
 │   └- :Str<:TChar>         - базис выбирает программа (Data=6) (:StrTChar)
 │
 ├- :Tensors                                         - многомерные массивы
 │   ├- :DenseTensor
 │   └- :SparseTensor
 │
 ├- :Containers                                      - контейнеры
 │   ├- :Vector              - динамический массив
 │   ├- :List                - 
 │   ├- :Map                 - ассоциативный массив
 │   ├- :Set                 - множество
 │   ├- :Deque               - двусторонняя очередь
 │   ├- :MultiMap            - мульти-отображение
 │   ├- :MultiSet            - мульти-множество
 │   ├- :FixedArray          - статический массив фиксированного размера
 │   └- :Dictionary          - универсальный словарь (:Dict - его алиас)
 │
 ├- :Structured                                     - структурированные типы
 │   ├- :Struct             - POD-структура
 │   ├- :Enum               - перечисление
 │   ├- :Tuple              - кортеж (времени компиляции)
 │   ├- :Variant            - типизированное объединение (tagged union)
 │   ├- :Optional<T>        - опциональное значение (встроенный native template → std::optional<T>)
 │   └- :Expected           - значение или ошибка
 │
 ├- :Callable                                       - вызываемые типы
 │   ├- :Function           - указатель на функцию
 │   ├- :Closure            - функция + захват контекста
 │   ├- :Coroutine          - сопрограмма
 │   ├- :Generator          - генератор (coroutine с co_yield)
 │   ├- :Method             - метод класса
 │   └- :Delegate           - указатель на метод
 │
 ├- :Classes                                        - классы и интерфейсы
 │   ├- :Class              - класс с vtable, виртуальные методы
 │   └- :Interface          - только методы, без данных
 │
 ├- :Pointers (RefType)                              - модификатор ссылки
 │
 ├- :Ranges                                         - диапазоны
 │   ├- :Range              - числовой диапазон
 │   ├- :Slice              - срез
 │   └- :View               - view на данные
 │
 ├- :Iterators                                      - итераторы
 │   ├- :Forward
 │   ├- :Bidirectional
 │   └- :RandomAccess
 │
 ├- :DateTime                                       - дата и время
 │   ├- :Duration
 │   └- :TimePoint
 │
 ├- :Async                                          - асинхронные типы
 │   ├- :Future
 │   └- :Awaitable
 │
 ├- :Sync                                           - синхронизация
 │   ├- :Thread
 │   ├- :Mutex
 │   └- :Condition
 │
 └- :Exceptions                                     - исключения
     ├- :Exception
     └- :Error

:Native                                              - нативные (FFI) типы
```

### Категории

| Категория | Назначение |
|-----------|------------|
| Any | Корень всех типов |
| Void | Отсутствие типа |
| Arithmetics | Числовые типы (с фиксированной точностью) |
| Strings | Символьные (`Chars`) и строковые (`Strings`) типы — семейства |
| Tensors | Многомерные массивы |
| Containers | Контейнеры |
| Structured | Структурированные типы |
| Callable | Вызываемые типы |
| Classes | Классы с vtable и интерфейсы |
| Ranges | Диапазоны и срезы |
| Iterators | Итераторы |
| DateTime | Дата и время |
| Async | Асинхронные типы |
| Sync | Синхронизация |
| Exceptions | Исключения и ошибки |
| Native | Нативные (FFI) типы |

### Группы

Каждая группа принадлежит одной или нескольким категориям. Автоматическое приведение (promotion) существует только внутри числовых групп; внутри `Chars`/`Strings` допустимо ТОЛЬКО равенство семейства (Data).

| Группа | Категория(и) | Data встроенных | Описание |
|--------|-------------|-----------------|----------|
| Any | Any | - | Любой тип (корень иерархии, Data=0) |
| Void | Void | 1=Void, 2=None | Отсутствие / неинициализировано |
| Logical | Arithmetics | 1=Bool | Логический тип |
| Integers | Arithmetics | 8,16,32,64 | Целые знаковые |
| Chars | Strings | 1=Char, 2=Char8, 3=Char16, 4=Char32, 5=WChar, 6=TChar | Символьные типы (элементы строк, НЕ числа; Data — код семейства) |
| Strings | Strings | 1=Str<Char>, 2=Str<Char8>, 3=Str<Char16>, 4=Str<Char32>, 5=Str<WChar>, 6=Str<TChar> | Строковые типы (Data — код семейства; плоские StrChar… — имена инстансов) |
| Unsigned | Arithmetics | 8,16,32,64 | Целые беззнаковые (FFI) |
| Numbers | Arithmetics | 16,32,64 | Числа с плавающей точкой |
| BFloat | Arithmetics | 16=BFloat16 | BFloat16 |
| Complex | Arithmetics | 32,64 | Комплексные числа |
| ArbitraryPrecision | Arithmetics | 1=Rational, 2=BigInteger | Произвольная точность (Rational построен на BigInteger) |
| Dicts | Containers | 1=Dict | Универсальный словарь (гетерогенный контейнер) |
| Tensors | Tensors | - | Тензоры (в реестре) |
| Containers | Containers | - | Контейнеры (в реестре) |
| Structured | Structured | - | Struct, Enum, Variant и др. (в реестре) |
| Callable | Callable | - | Function, Closure и др. (в реестре) |
| Classes | Classes | - | Class, Interface (в реестре) |
| Ranges | Ranges | - | Диапазоны (в реестре) |
| Iterators | Iterators | - | Итераторы (в реестре) |
| DateTime | DateTime | - | Дата и время (в реестре) |
| Async | Async | - | Future, Awaitable (в реестре) |
| Sync | Sync | - | Thread, Mutex (в реестре) |
| Exceptions | Exceptions | - | Exception, Error (в реестре) |
| Native | Native | - | FFI-типы (в реестре) |

Литерал диапазона `start..stop[..step]` (`1..10`, `0..$var..0.01`, `0..100:Rational`) парсится в
AST-узел `RangeExpr`; элементный тип (Int→Int64, Float→Double, Rational при `:Rational`-аннотации,
иначе Any) выводится join'ом типов операндов и параметризует **`Range<Elem>`** — инстанс
абстрактного native-шаблона `:Range` (`getOrCreateRangeType`) → C++-тип `trust::Range<Elem>` (инклюзивная
семантика `a..b`, ленивый итератор, `count/contains/at/toVector/toDict/...`). Переменная диапазона
получает конкретный тип `Range<Int64>`/`Range<Rational>`/… → `trust::Range<...>`. Методы объявлены
один раз на `:Range` с именованным параметром `Elem` и подставляются при резолве: `$a.at(0)` возвращает
`Elem`. Абстрактный `:Range` (Group=kRanges, Data=0) в C++ не имеет единого имени: конкретный
`trust::Range<Elem>` задаётся инициализатором; в позиции без инициализатора — диагностика кодогена.

## Алиасы (синонимы)

Алиас - альтернативное имя для существующего типа. Разрешаются через TypeSystem.

| Алиас | Базовый тип | Назначение |
|-------|-------------|------------|
| Any | kAnyType (Group=Any, Data=0) | Обобщённый тип |
| Byte | UInt8 | Беззнаковый байт |
| Word | UInt16 | Беззнаковое слово |
| DWord | UInt32 | Беззнаковое двойное слово |
| DDWord | UInt64 | Беззнаковое четверное слово |
| Single | Float32 | Число с плавающей точкой (4 байта) |
| Double | Float64 | Число с плавающей точкой (8 байт) |
| SysChar | WChar | Системный символ (C++ `wchar_t`) |
| StrSysChar | StrWChar | Системная строка (C++ `std::wstring`) |
| String | StrChar | Байтовая строка (C++ `std::string`-класс) |
| Integer | Int64 | Целочисленный тип максимальной поддерживаемой ширины |
| List | (Vector) | Упорядоченный список |

## Класс жизненного цикла (TypeClass)

Каждый тип (встроенный или реестровый) относится к одному из четырёх классов:

- **Trivial** - нет конструктора/деструктора/виртуальных функций. Допускает memcpy.
- **Relocatable** - есть конструктор и деструктор, нет виртуальных. Допускает relocation.
- **NonTrivial** - полноценный конструктор/деструктор/move.
- **Polymorphic** - есть виртуальная таблица.

Для встроенных типов класс — **явный факт** seed-регистрации (`makeBuiltinTypeKind`), а НЕ производное от
`Data`: у строк `Data` — код семейства, у `Dict`/`Rational` — вид. Строки (`Str*`), `Rational`, `BigInteger`,
`Dict` и access-обёртки — `NonTrivial`; `Char*`, числовые типы, `Bool`, `Complex32/64` — `Trivial`.

## Модификатор ссылки (RefType)

Модификатор, закодированный в TypeKind (биты 16–19), плоский enum. Один признак ссылки на объявление;
`0` — вида ссылки нет (тип-значение, не значение перечисления), `8–15` — недопустимы (fail-closed).

| Значение | Имя | Семантика |
|----------|-----|-----------|
| 0 | — | вида ссылки нет (тип-значение) |
| 1 | shared | совместное владение (shared_ptr) |
| 2 | weak | слабая (не владеющая) ссылка |
| 3 | unique | исключительное владение (`std::unique_ptr<T>` / `std::unique_ptr<T, D>` с deleter'ом) |
| 4 | ptr | сырой указатель (`*`) — совместимость с C++ |
| 5 | mptr | указатель на член (`::*`) |
| 6 | ref | ссылка (`&`) — совместимость с C++ |
| 7 | rref | rvalue-ссылка (`&&`) — совместимость с C++ |

`T**` — композиция `ptr<ptr<T>>`; охранник доступа — библиотечный `trust::Locker<T>` (не вид ссылки).

Вид задаётся атрибутом `@[reftype(имя)@]` у ТИПА (после ':') или у переменной. Имя можно указывать
**без кавычек** (рекомендуется - как в Rust `#[repr(C)]`, D `@safe`) или **в строке** `@[reftype("имя")@]`:
параметры атрибутов хранятся как текст, обе формы эквивалентны. Подробная модель ссылок, причины
выбора и ограничения - в [REFType.md](REFType.md).
Альтернативно вид ссылки задаётся символическим маркером (позиция определяет смысл, см.
`syntax/grammar/SYNTAX.md` «Ссылочные типы»): у ТИПА - `x : &*Int32` (shared), `u : &!Int32` (unique),
`w : &?Int32 := &? x` (weak); у ПЕРЕМЕННОЙ (только при опущенном типе, авто-вывод) - `&* x := 5`,
`&! u := 10`, `&? w := &? x`. Вид задаётся ровно в одной позиции; один и тот же вид в обеих позициях
(например `&* x : &*Int32`) - предупреждение `-Wref-kind-dup` (default Warning), разные виды
(`&* x : &!Int32`) - ошибка `reference kind mismatch`. Маркеры композиционируются в одном типе:
`x : &* &* Int32` = `shared<shared<Int32>>` (внешний вид левее). В выражении `& expr` - обычная
ссылка `T&` (`ref`) из value/`ref`/`shared`/`weak`/`unique` (в т.ч. `& shared` → `ref<shared<T>>`, НЕ weak;
`*` на ссылке не применяется; `@[dependent@]` помечает зависимое представление),
`&? expr` - `weak`-наблюдатель только из `shared`; `* expr` - доступ к данным, `a :=: b` - swap
(std::swap), `var :=: _` - std::move(var).


## Битовая структура TypeKind

`TypeKind` - `uint32_t`, упакованные характеристики типа без обращения к реестру:

| Биты | Поле | Бит | Диапазон | Назначение |
|------|------|-----|----------|------------|
| 0–7 | Group | 8 | 0..255 | Идентификатор группы (плоский enum) |
| 8–15 | Data | 8 | 0..255 | Код данных: 0 = абстрактный (группа), ≠0 = конкретный тип; смысл кода задаёт Group (размер в bits для числовых/символьных, **код семейства** для `kChars`/`kStrings`, вид/вариант для реестровых) |
| 16–19 | RefType | 4 | 0..15 | Вид ссылки (плоский enum): shared/weak/unique/ptr/mptr/ref/rref; 0 = вида нет; 8–15 недопустимы |
| 20–21 | TypeClass | 2 | 0..3 | Класс жизненного цикла: Trivial/Relocatable/NonTrivial/Polymorphic |
| 22 | SizeUnit | 1 | 0..1 | Единица Data: 0 = bits, 1 = bytes |
| 23 | BuiltinFlag | 1 | 0..1 | Флаг ПРЕДОБЪЯВЛЕННОГО типа (seed: `registerBuiltinType()`/встроенные алиасы; пользовательский алиас сбрасывает) |
| 24 | TrustFlag | 1 | 0..1 | Флаг «тип несёт trust-условия» (семантический дифференциатор: тип с условиями ≠ идентичный без) |
| 25 | HasAttrsFlag | 1 | 0..1 | Флаг «тип несёт атрибуты» (признак для сравнения типов: требует обращения к реестру) |
| 26 | PointeeConstFlag | 1 | 0..1 | Низкоуровневый const pointee (`const T*`): **ЧАСТЬ identity** (TypeId/TypeKey), в отличие от top-level `kConstFlag` в qualifier-байте; ставится на узел ссылки |
| 27–31 | Reserved | 5 | 0..31 | Будущие флаги |

- **Data=0 → абстрактный тип (группа); Data≠0 → конкретный тип.** `Data` — группо-зависимый код:
  для встроенных это размер, для реестровых — вид/вариант (Tuple/Range/Array/Tensor/record).
  `isBuiltinConcrete(k) == (typeDataOf(k) != 0)` означает «есть конкретные данные», но НЕ «встроенный»:
  встроенность — `isBuiltinType` по `registry_index`.
- **TypeId** (8-байтовый класс) = { TypeKind (верхние 32) | registry_index (нижние 24 бита) }. Байт 24–31
  младшей половины — **qualifierы** (`kConstFlag` bit 30, `kInferredFlag` bit 31, остальные
  зарезервированы). `TypeId` — identity-value: qualifier-биты **не входят** в идентичность и
  снимаются `getUnqualifiedType`/`getRegistryIndex`/`getDesugaredTypeId`; `isUnqualifiedType` проверяет
  отсутствие qualifier-байта. `operator==`/`operator<=>`/`std::hash<TypeId>` сравнивают и хешируют ТОЛЬКО
  identity (qualifier-байт снимается), `raw()` — полное сырое представление (граница контракта/диагностика), а не
  значение для сравнения типов. `QualType` — qualifier-view того же raw (identity + const/inferred);
  только `QualType` создаёт/меняет qualifier-биты.
- **Определение `TypeId`/`QualType` — одно на компилятор и рантайм:**
  `include/runtime/trust/type_state.hpp` (публикуется пакетом как `trust/type_state.hpp`; компилятор
  подключает его как `runtime/trust/type_state.hpp`). На границе с рантаймом (`trust::Any`)
  identity встроенных типов приводится к виду «только TypeKind» (`registry_index = 0`): слот реестра
  компилятора в рантайме не воспроизводим. Номинальные пользовательские типы сохраняют `registry_index`.
- **HasAttrsFlag (bit 25)** — признак «в типе привязаны атрибуты» (тип зарегистрирован с атрибутами,
  напр. встроенные политики доступа `Group::kAccessPolicy`). Используется `TypeSystem::typesEqual`
  как fast-path: если **ни у одного** из сравниваемых типов флага нет, сравнение идёт по `TypeId`
  (дёшево, **без** обращения к реестру); если флаг есть **хотя бы у одного** — полное сравнение через
  реестр (канонический тип + атрибуты + данные). Это ровно тот же принцип, что и `TrustFlag`.
- **TrustFlag (bit 24)** — тип несёт доверительные условия: интернируется/сравнивается раздельно от
  идентичного типа без условий (`TypeKey::kind` включает бит).

## Правила автоматического приведения (promotion)

- **Внутри группы:** автоматически к большему (Int8 → Int16 → Int32 → Int64; Float32 → Float64)
- **Между группами одной категории:** только явный Cast
- **Unsigned ↔ Integers:** только явный Cast
- **Bool + любой арифметический:** ошибка компиляции
- **Rational + любой:** ошибка компиляции
- **Complex + Numbers:** ошибка компиляции
- **Разные категории:** ошибка компиляции
- **Narrowing (с потерей точности):** запрещён, только явный каст
  (включая `Float64 → Int*`/`UInt*` и `Float64 → Float32`; действует в init/assign/`@return`/
  аргументе вызова/элементе литерала; единый владелец — `types/type/numeric_conversion.hpp`).
  Исключение для констант: целочисленный литерал, влезающий в цель, и вещественный литерал
  в вещественной цели принимают тип цели.

Детали реализации TypeKind (битовая структура, Group, Data, RefType, TypeClass) - в общем заголовке контракта представления
[`runtime/trust/type_state.hpp`](../../runtime/trust/type_state.hpp) (константы сдвигов/масок и `Group`).

| 28–31 | reserved | — | — | Свободные биты TypeKind; capability `static_view` хранится в overlay `TypeStore`, не в битах kind |
