# Система типов TrustLang

*TrustLang* имеет закрытую систему типов. Пользовательские типы данных создаются как экземпляры существующих групп, регистрируемые в TypeSystem.

Система типов построена по иерархическому принципу с трёхуровневой структурой: **Категория → Группа → Конкретный тип**.

- **Категория** - самое общее семейство типов (Arithmetics, Strings, Containers, Callable и т.д.). Категория определяет допустимые операции с типами.
- **Группа** - детализация внутри категории (Integers, Unsigned, Numbers, Function, Closure и т.д.). Автоматическое приведение (promotion) существует только внутри числовых групп; для `kChars`/`kStrings` допустимо ТОЛЬКО равенство семейства.
- **Конкретный тип** - конкретный тип данных (Int8, Int64, Float64, std::string, DenseTensor и т.д.).

Типы разделяются на два класса:

- **Встроенные** - закодированы в TypeKind (Data≠0). Integers, Unsigned, Numbers, BFloat, Complex, ArbitraryPrecision, Logical, Void, Chars (`Char`/`Char8`/`Char16`/`Char32`/`WChar`/`TChar`), Strings (`std::basic_string<Elem, Traits, Alloc>`: `std::string`/`std::wstring`/`std::u16string`/`std::u32string`/`std::u8string` — seed-имена).
- **Реестровые** - хранятся в TypeSystem (Data=0). Tensors, Containers, Structured, Callable, Classes, Ranges, Iterators, Async, Sync, Exceptions, Native. Конкретные экземпляры создаются при инициализации.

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
 │   │                        (вторые имена :Byte :Word :DWord :DDWord)
 │   ├- :Numbers            →  :Float16 → :Float32 → :Float64
 │   │                        (вторые имена :Single :Double)
 │   ├- :BFloat             →  :BFloat16
 │   ├- :Complex            →  std::complex<:Float32>, std::complex<:Float64>  (C++ std::complex<T>; вторые имена :Complex32/:Complex64)
 │   └- :ArbitraryPrecision →  :BigInteger, :Rational  (Rational построен на BigInteger; trust::BigInteger/trust::Rational)
 │
 ├- :Chars                                            - символьные типы (элементы строк, НЕ числа)
 │   ├- :Char                - C++ char        (Data=1)
 │   ├- :Char8               - C++ char8_t     (Data=2)
 │   ├- :Char16              - C++ char16_t    (Data=3)
 │   ├- :Char32              - C++ char32_t    (Data=4)
 │   ├- :WChar               - C++ wchar_t     (Data=5)   (второе имя :SysChar)
 │   └- :TChar               - C++-тип выбирает программа (Data=6)
 │
 ├- :Strings                                         - строковые типы (C++ std::basic_string<CharT, Traits, Alloc> — единый шаблон, полный ABI)
 │   ├- std::basic_string<:Char>          - std::string   (Data=1)
 │   ├- std::basic_string<:Char8>         - std::u8string (Data=2)
 │   ├- std::basic_string<:Char16>        - std::u16string(Data=3)
 │   ├- std::basic_string<:Char32>        - std::u32string(Data=4)
 │   ├- std::basic_string<:WChar>         - std::wstring  (Data=5)
 │   └- std::basic_string<:TChar>         - базис выбирает программа (Data=6) (std::basic_string<TChar>)
 │
 ├- :Tensors                                         - многомерные массивы (trust::Tensor / trust::SparseTensor)
 │   ├- :Tensor (второе имя :DenseTensor)
 │   └- :SparseTensor
 │
 ├- :Containers                                      - контейнеры
 │   ├- std::vector<Elem, Alloc>    - динамический массив (C++ std::vector; вторые имена :Vector/:TVector/vector)
 │   ├- std::array<Elem, N>         - фиксированный массив (C++ std::array; вторые имена :Array/:TArray/array)
 │   ├- std::span<Elem>             - невладеющий view (C++ std::span; read-only — std::span<Elem^> = std::span<const Elem>)
 │   └- :Dict                       - универсальный гетерогенный словарь (второе имя :Dictionary; trust::Dict)
 │   (std::map/set/multiset/multimap/unordered_*/deque/list/forward_list/stack/queue/priority_queue —
 │    нативные C++-классы/шаблоны, объявляются модулями stdcpp/*.src)
 │
 ├- :Structured                                     - структурированные типы
 │   ├- :Struct             - POD-структура
 │   ├- :Enum               - перечисление (целочисленное — C++ enum; иначе trust::Enum)
 │   ├- :Tuple              - языковой кортеж (C++ std::tuple<...>; trust-идентичность)
 │   ├- :Variant            - типизированное объединение (носитель std::variant<...>; trust-идентичность)
 │   └- std::optional<T>    - опциональное значение (C++ std::optional; вторые имена :Optional/Optional/optional)
 │
 ├- :Callable                                       - вызываемые типы
 │   ├- :Function           - значение-функция (C++ std::function<...>)
 │   ├- :Closure            - функция + захват контекста (номинальный closure-тип generic-лямбды)
 │   ├- :Coroutine          - сопрограмма
 │   ├- :Generator          - генератор (coroutine с co_yield)
 │   ├- :Method             - метод класса
 │   └- :Delegate           - указатель на метод
 │
 ├- :Classes                                        - классы и интерфейсы
 │   ├- :Class              - класс с vtable, виртуальные методы
 │   ├- :Interface          - только методы, без данных
 │   └- :IComparable, :IEquatable - системные интерфейсы-core (ограничения ключей контейнеров)
 │
 ├- :Ranges                                         - диапазоны
 │   └- :Range<Elem>        - числовой диапазон (trust::Range<Elem>)
 │
 ├- :Iterators                                      - итераторы
 │   ├- :Forward
 │   ├- :Bidirectional
 │   └- :RandomAccess
 │
 ├- :Async                                          - асинхронные типы (trust-идентичность by design — уровень языка)
 │   ├- :Future
 │   └- :Awaitable
 │
 ├- :Sync                                           - синхронизация (trust-идентичность by design — уровень языка)
 │   ├- :Thread
 │   ├- :Mutex
 │   └- :Condition
 │
 └- :Exceptions                                     - исключения
     ├- std::exception (вторые имена :Exception/:exception; C++ std::exception, полный ABI)
     └- :OperationCancelled (trust::OperationCancelled)

:Native                                              - нативные (FFI) типы: :TypeInfo (trust::RuntimeTypeInfo),
                                                       :MetaInfo (trust::MetaInfo), :FreeDeleter/:FileDeleter, %cpp-классы
```

> Категория `DateTime` (`Group::kDateTime`) зарезервирована: зарегистрированного встроенного типа в ней нет; точки времени — нативные классы `std::chrono::<clock>::time_point` модуля `chrono`.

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
| DateTime | Дата и время (категория зарезервирована; время — `std::chrono` в модуле `chrono`) |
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
| Strings | Strings | 1=std::string, 2=std::u8string, 3=std::u16string, 4=std::u32string, 5=std::wstring, 6=basic_string<TChar> | Строковые типы (Data — код семейства; имена инстансов) |
| Unsigned | Arithmetics | 8,16,32,64 | Целые беззнаковые (FFI) |
| Numbers | Arithmetics | 16,32,64 | Числа с плавающей точкой |
| BFloat | Arithmetics | 16=BFloat16 | BFloat16 |
| Complex | Arithmetics | - (native-шаблон std::complex<T>) | Комплексные числа (C++ std::complex) |
| ArbitraryPrecision | Arithmetics | 1=Rational, 2=BigInteger | Произвольная точность (Rational построен на BigInteger) |
| Dicts | Containers | 1=Dict | Универсальный словарь `:Dict` (второе имя `:Dictionary`; гетерогенный) |
| Tensors | Tensors | - | `:Tensor`/`:SparseTensor` (trust; конкретные `Tensor<Elem, shape>`) |
| Containers | Containers | - | native-шаблоны `std::vector`/`std::array`/`std::span` (полный C++ ABI) |
| Structured | Structured | - | Struct, Enum, Variant, Tuple; native-шаблон `std::optional<T>` |
| Callable | Callable | - | Function (`std::function`), Closure, Coroutine, Generator, Method, Delegate |
| Classes | Classes | - | Class, Interface, IComparable, IEquatable |
| Ranges | Ranges | - | Диапазоны (в реестре) |
| Iterators | Iterators | - | Итераторы (в реестре) |
| DateTime | DateTime | - (зарезервирована) | встроенного маркера/типа в группе нет; точки времени — нативные классы `std::chrono::<clock>::time_point` (модуль chrono) |
| Async | Async | - | Future, Awaitable (в реестре) |
| Sync | Sync | - | Thread, Mutex, Condition (trust-идентичность by design — уровень языка); политики доступа (AccessMutex/…/AccessShared) |
| Exceptions | Exceptions | - | `std::exception` (canonical, полный ABI), `std::stdexcept`-производные из `.src`, OperationCancelled |
| Native | Native | - | FFI-типы: TypeInfo (`trust::RuntimeTypeInfo`), MetaInfo (`trust::MetaInfo`), deleter-политики, %cpp-классы |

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
| :Byte | :UInt8 | Беззнаковый байт |
| :Word | :UInt16 | Беззнаковое слово |
| :DWord | :UInt32 | Беззнаковое двойное слово |
| :DDWord | :UInt64 | Беззнаковое четверное слово |
| :Single | :Float32 | Число с плавающей точкой (4 байта) |
| :Double | :Float64 | Число с плавающей точкой (8 байт) |
| :Integer | :Int64 | Целочисленный тип максимальной поддерживаемой ширины |
| :SysChar | :WChar | Системный символ (C++ `wchar_t`) |
| :Dictionary | :Dict | Универсальный словарь |
| :DenseTensor | :Tensor | Плотный тензор |

Вторые имена стандартных шаблонов (`:Vector`/`:TVector`/`vector`, `:Array`/`:TArray`/`array`,
`:Optional`/`:TOptional`/`optional`, `:Complex32`/`:Complex64`, `Exception`/`exception`) объявляются
в `.src` (`::-`) — это тот же `TypeId`, канонические C++-имена (`std::vector`, `std::array`,
`std::optional`, `std::complex<T>`, `std::exception`) — в namespace `std`.

## Соответствие C++ stdlib

Прямой аналог в C++ stdlib → каноническое C++-имя и полный C++ ABI (базовый класс/шаблон со списком методов без обёрток; ошибки — стандартные исключения); trust-имена — вторые имена того же `TypeId`. Trust-идентичность остаётся у функционально более широких/не имеющих прямого аналога типов (`Dict`, `OrderedMap`, `Range`, `BigInteger`, `Rational`, `Tensor`, `Iterator`, `IntrusivePtr`, `AccessShared`, `Any`, `Variant`, `MetaInfo`, `TypeInfo`, `:Tuple`) и by design у потоков/async/синхронизации (реализуются уровнем языка: `@[thread@]`, политики доступа, `ThreadJob`). Streams (`<iostream>`/`<sstream>`/`<ios>`) и `std::initializer_list` не вводятся (нет потоковых операторов; список инициализации — синтаксис литералов). Под целевой стандарт ниже требуемого std-сущностью тот же `TypeId` связывается с trust-реализацией (companion-заголовки `stdlib/builtin/*.hpp`): `optional`/`expected`/`string_view`/`span`/`format`/`filesystem`. Полная таблица — `docs/content/ru/docs/types/concept.md`.

## Класс жизненного цикла (TypeClass)

Каждый тип (встроенный или реестровый) относится к одному из четырёх классов:

- **Trivial** - нет конструктора/деструктора/виртуальных функций. Допускает memcpy.
- **Relocatable** - есть конструктор и деструктор, нет виртуальных. Допускает relocation.
- **NonTrivial** - полноценный конструктор/деструктор/move.
- **Polymorphic** - есть виртуальная таблица.

Для встроенных типов класс — **явный факт** seed-регистрации (`makeBuiltinTypeKind`), а НЕ производное от
`Data`: у строк `Data` — код семейства, у `Dict`/`Rational` — вид. Строки (семейство `std::basic_string`), `Rational`, `BigInteger`,
`Dict` и access-обёртки — `NonTrivial`; `Char*`, числовые типы, `Bool`, `std::complex<Float32/Float64>` — `Trivial`.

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
  для встроенных это размер, для реестровых — вид/вариант (Tuple/Range/Tensor/record).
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
  (включая `Float64 → Int*`/`UInt*` и `Float64 → Float32`; действует в init/assign/`return`/
  аргументе вызова/элементе литерала; единый владелец — `types/type/numeric_conversion.hpp`).
  Исключение для констант: целочисленный литерал, влезающий в цель, и вещественный литерал
  в вещественной цели принимают тип цели.

Детали реализации TypeKind (битовая структура, Group, Data, RefType, TypeClass) - в общем заголовке контракта представления
[`runtime/trust/type_state.hpp`](../../runtime/trust/type_state.hpp) (константы сдвигов/масок и `Group`).

| 28–31 | reserved | — | — | Свободные биты TypeKind; capability `static_view` хранится в overlay `TypeStore`, не в битах kind |
