---
title: Система типов
weight: 1
tags: [types, oop, collections, generics]
---

## Принципы {#principles}

*TrustLang* имеет **закрытую систему типов**: любой новый тип данных обязательно наследует
(расширяет) один из уже существующих. Это напоминает модель `Object` в Java, но без физического наследования (без боксинга простых типов в объекты).
Этот подход является основой для [обобщённого программирования](generics/), когда производный тип наследует набор операций «родительского» типа,
и продолжает работать со всеми его наследниками.

Имя типа, начинающееся с двоеточия (например, `:Int32`), указывается после идентификатора.
Тип можно указать явно или использовать автоматический вывод типа.

Автоматическое приведение типов возможно только между совместимыми типами, а в остальных случаях требуется
явное [преобразование типов](#conversion).

## Категории типов {#categories}

Типы данных разделяются на **простые** (скалярные, не расширяемые) и **составные**
(контейнерные и определяемые пользователем). Кратко по категориям (подробности — на
соответствующих страницах раздела):

| Категория | Типы | Описание на странице |
|---|---|---|
| Целые | `:Int8`…`:Int64`, беззнаковые `:UInt8`…`:UInt64` (вторые имена `:Byte`, `:Word`, `:DWord`), `:Bool` | [Числа и тензоры](numbers/) |
| Числа с плавающей точкой | `:Float16`, `:Float32`, `:Float64` | [Числа и тензоры](numbers/) |
| Произвольная точность | рациональные `m\n` и `:BigInteger` (GMP) | [Числа и тензоры](numbers/) |
| Опциональные | `std::optional<T>` — каноническое C++-имя (вторые имена `Optional`, `optional`), маркер объявления `x? : T` | [Опциональные значения](optional/) |
| Строки | `:std::string` (UTF-8), `:std::u8string/16/32`, `:std::wstring`, `:std::basic_string<TChar>` (выбор программы) | [Символьные строки](strings/) |
| Последовательности | `std::vector<Elem>` (динамический; вторые имена `:Vector`, `Vector`, `vector`), `std::array<Elem, N>` (фиксированный; вторые имена `:Array`, `Array`, `array`) — встроенные C++-шаблоны (полный C++ ABI) | [Диапазоны, массивы и тензоры](containers/) |
| Диапазоны | `:Range<Elem>` — trust-тип (прямого аналога в C++ stdlib нет) | [Диапазоны, массивы и тензоры](containers/) |
| Словари | `:Dict` (второе имя `:Dictionary`; позиционные и именованные элементы; trust-тип) | [Словари и наборы](dicts/) |
| Пользовательские | перечисления `:Enum`, варианты `:Variant`, языковой кортеж `:Tuple` (именованные поля), C++-шаблон `std::tuple<T...>` (`<tuple>`), алиасы `::=` (новый тип) и `::-` (второе имя существующего) | [Словари и наборы](dicts/) |
| Классы и записи | `:Struct` (строго POD), `:Class` (наследование, видимость, вложенные типы, виртуальные методы), расширение классов | [Классы](class/) |
| Функции | свободные функции и методы, именованные/опциональные параметры, атрибуты чистоты, наборы типов, лямбды, корутины, перегрузка | [Функции](funcs/) |
| Нативные | импорт и предварительное объявление C/C++-типов и шаблонов | [Нативные типы](native/) |

Переменные могут хранить значение напрямую либо быть **ссылочными** типами — см. [Управление памятью](../safety/memory/).

## Соответствие типам C++ stdlib {#cpp-stdlib}

Если у типа есть прямой аналог в стандартной библиотеке C++, TrustLang использует его каноническое
C++-имя и полный C++ ABI (базовый класс/шаблон со списком методов без обёрток; обработка ошибок —
стандартные исключения). Trust-идентичность сохраняют только более функциональные типы и типы без
прямого std-аналога (с C++-генерацией, где возможно).

| TrustLang | C++ stdlib (полный ABI) |
|---|---|
| `std::string`, `std::wstring`, `std::u8string`/`u16string`/`u32string`, `std::basic_string<TChar>` | `std::basic_string<CharT, Traits, Alloc>` |
| `std::string_view` (`std::basic_string_view`) | `std::basic_string_view<CharT, Traits>` |
| `std::vector<Elem>` | `std::vector<Elem, Alloc>` |
| `std::array<Elem, N>` | `std::array<Elem, N>` |
| `std::optional<T>` (C++17; под C++11/14 — trust-реализация `trust::Optional<T>`/`trust::nullopt`, ошибка `trust::BadOptionalAccess`) | `std::optional<T>` |
| `std::expected<T, E>` (C++23; под C++11..20 — trust-реализация `trust::Expected<T,E>`/`trust::Unexpected<E>`, ошибка `trust::BadExpectedAccess<E>`) | `std::expected<T, E>` |
| `std::bitset<N>` | `std::bitset<N>` |
| `std::valarray<T>` | `std::valarray<T>` |
| `:Function<:Ret, :Args...>` (функциональный тип-значение) | `std::function<Ret(Args...)>` |
| `std::pair<A,B>`, `std::tuple<...>` | `std::pair`, `std::tuple` |
| `std::map`/`std::set`/`std::unordered_*`/`std::deque`/`std::list`/`std::stack`/`std::queue` | те же классы C++ (`std::map<K,V>::value_type` = `std::pair<const K, V>`) |
| `std::span<Elem>` (мутабельный), `std::span<Elem^>` = `std::span<const Elem>` (read-only view среза) | `std::span<Elem>`, `std::span<const Elem>` |
| `std::atomic<T>` (вторые имена `Atomic`/`atomic`) | `std::atomic<T>` |
| `shared<T>`, `weak<T>`, `unique<T[,D]>` (виды ссылок владения) | `std::shared_ptr<T>`, `std::weak_ptr<T>`, `std::unique_ptr<T[,D]>`; синхронизированные — `trust::AccessShared`/`trust::Weak<AccessShared>` (см. [Управление памятью](../safety/memory/)) |
| `std::chrono::steady_clock::time_point`, `std::chrono::system_clock::time_point` (член-типы часов) | те же вложенные типы |
| `std::uniform_int_distribution<T>`, `std::uniform_real_distribution<T>` | те же шаблоны `<random>` |
| `std::ratio<Num,Den>`, `std::kilo`/`std::milli`/… | те же шаблон и имена `<ratio>` |
| `std::chrono::duration<Rep,Period>`, `std::chrono::nanoseconds`/`milliseconds`/`seconds`/… | те же `<chrono>` |
| `std::numeric_limits<T>` | тот же `<limits>` |
| `std::exception_ptr`, `std::current_exception`, `std::rethrow_exception` | `<exception>` |
| `std::reference_wrapper<T>`, `std::ref`/`std::cref` | `<functional>` |
| `std::complex<Float32/Float64>` (вторые имена `Complex32`/`Complex64`) | `std::complex<float/double>` |
| `std::exception` (вторые имена `Exception`/`exception`), `std::runtime_error`, `std::out_of_range`, `std::bad_cast`, `std::bad_optional_access`, `std::bad_expected_access<E>`, `std::bad_alloc`, `std::format_error`, `std::filesystem::filesystem_error`, … | те же C++-исключения |
| `:Enum` (целочисленные значения) | C++ `enum`; иначе `trust::Enum` (trust-идентичность) |
| `:Tuple` (языковой кортеж с именованными полями) | `std::tuple<...>` (trust-идентичность; позиционный `std::tuple<T...>` — отдельный C++-шаблон из `<tuple>`) |
| `:BigInteger`, `:Rational`, `:Dict`, `:OrderedMap`, `:Range`, `:Tensor`, `Iterator`, `IntrusivePtr`, `AccessShared` | trust-идентичность (прямого std-аналога нет; C++-генерация где возможно) |
| `:Any`, `:Variant`, `:MetaInfo`, `:TypeInfo` | trust-идентичность: функционально шире прямых std-аналогов (`std::any` — ветка хранения `trust::Any`; `std::variant` — носитель `:Variant`; `std::type_info` — поле `trust::RuntimeTypeInfo`; `std::meta::info` — аналог `:MetaInfo`) |
| `PThread`, `ThreadJob`, `ThreadAttributes`, `AsyncTask`, `SyncGenerator`/`AsyncGenerator`, `AsyncPool`, `AsyncMutex` | trust-идентичность by design (реализуются средствами языка: контракт `@[thread@]`, политики доступа, доставка ошибок `ThreadJob`) |

Вторые имена (`:Vector`/`Vector`, `:Array`/`Array`, `std::optional` → `Optional`/`TOptional`, `:Byte`/`:Word`/`:DWord`, `:Single`/`:Double`, `:Dictionary`, `:Complex32`/`:Complex64`, `Exception`) — тот же `TypeId`, не отдельные типы; в примерах и таблицах используются канонические std-имена. Ошибки — стандартные исключения C++ (форматирование `std::format` и динамическая format-строка → `std::format_error`, printf-стиль → `std::runtime_error`).

**C++11-fallback:** если целевой стандарт ниже требуемого std-сущностью, та же сущность связывается с trust-реализацией (тот же `TypeId`, companion-заголовок): `std::optional`/`std::expected` (`trust::Optional`/`trust::Expected`), `std::string_view` (`trust::StringView`), `std::span` (`trust::Span`), `std::format`/`std::format_error` (`trust::format`/`trust::FormatError`; поля `{}`/`{N}`, спецификатор формата — fail-closed), `std::filesystem` (`trust::Path`/`trust::FilesystemError`/`trust::fs*`). Под стандартом, где std-сущность есть, — строго канонический std (полный ABI). Динамическая format-строка (`trust::formatDynamic`) и `@print` требуют C++20.

**Решения по trust-идентичности:** потоки, асинхронность и синхронизация реализуются средствами языка (контракт `@[thread@]`, политики доступа, доставка ошибок `ThreadJob`), поэтому остаются trust-идентичностью by design. Stream-классы (`<iostream>`, `<sstream>`, `<ios>`) и `std::initializer_list` не вводятся: в языке нет потоковых операторов ввода/вывода, а список инициализации реализуется синтаксисом литералов.

## Явное преобразование типов {#conversion}

Явное преобразование выполняется вызовом функции с именем целевого типа.

```trust
f := 3.14;          # Автоматический вывод типа
b := 1:Bool;        # Явное указание типа

# Явное приведение типа
n := :Int32(3.14);  # число с плавающей точкой → целое
b := :Bool(5);      # число → логическое (0/1)
f := :Float64(n);   # целое → число с плавающей точкой
```

Приведение выполняется **с контролем диапазона**: если значение не помещается в целевой тип,
возникает ошибка — как на этапе компиляции для известных значений, так и в рантайме для
переменных.

## Операции с типами {#operations}

Различные операции над типами и их использование для ограничений типов описаны в разделе [типовые ограничения](constraints/).

