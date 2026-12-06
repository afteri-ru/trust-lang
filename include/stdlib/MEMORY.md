# MEMORY.md

> scope: include/stdlib
> role: persistent-memory
> last_reviewed: 2026-12-05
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
- **⚠ Два контейнера последовательности — два модуля реализации:** `builtin/array.src` реализует
  `:Array` (фиксированный C++ `std::array`, `<array>`, без роста), `builtin/vector.src` — `:Vector`
  (динамический C++ `std::vector`, `<vector>`, с ростом). Это РАЗНЫЕ builtin-типы (SequenceContainerKind);
  `stdcpp/vector.src` — точный алиас `:Vector`, НЕ `:Array`.
- **`stdcpp/*.src` — точные алиасы нативных шаблонов:** `set/multiset/multimap/deque/list/forward_list/stack/
  queue/priority_queue/unordered_set/unordered_map/unordered_multiset/unordered_multimap` добавлены рядом с
  `string/string_view/vector/map`. Загрузка — `\\stdcpp\X();`, в `\std()` НЕ входят (по требованию).
  Методы, возвращающие ССЫЛКУ/view на внутренние данные (`data`, `c_str`), несут `@[dependent]`;
  iterator-возвраты (`begin/end/find`) НЕ объявлены: C++-итератор STL не есть type-erased `trust::Iterator`
  (нужен рантайм-адаптер — отложено, `.tasklog`).
- `core/` — только физическая раскладка исходников; архивные пути и публичное пространство
  имён `stdlib`/`include/stdlib` не меняются.
- **⚠ Системные исходы форматируемы:** `outcomes.hpp` специализирует `std::formatter` для
  `OutcomeMinus` (печатает `what()`), `OutcomeAny`/`OutcomePlus` (имя класса) — `@print("{}", e)`
  компилируется; без специализации `std::format` падает на `static_assert`.
- **⚠ `trust::Shared<V>` — конвертирующий конструктор для ковариантного upcast** (`Shared<Derived>` →
  `Shared<Base>` при `D*`→`B*`), сохраняет control block (`std::static_pointer_cast`); поддерживает
  передачу производного в параметр базового `shared`.
- Каждый пакет сам регистрирует свой target в `TRUST_PACKAGE_TARGETS`.

## Decisions

- `tensor` находится в дереве stdlib, потому что его потребитель — конечное приложение, а не
  компилятор.

## Relations

- Ядро stdlib — `core/MEMORY.md`; tensor — `tensor/MEMORY.md`.
- Механизм пакетов — `include/package/MEMORY.md`.