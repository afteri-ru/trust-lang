# MEMORY.md

> scope: include/stdlib/core/builtin
> role: persistent-memory
> last_reviewed: 2026-11-22
> review_period: 30

## Architecture

Реализации предобъявленных встроенных типов на самом TrustLang (`string`, `rational` — дефолт GMP,
`rational_openssl` — альтернатива, `dict`, `array`, `range`) и их C++-заголовки. Привязки методов
(`name := %member ...;`) для Array/Range тоже здесь: ядро объявляет только интерфейс (без C++-имён).
Default-реализации грузит зонтичный `\std();`.

## Facts and invariants

- **⚠ Встроенный тип — предобъявление + отдельная реализация:** здесь реализация оператором `=`
  (НЕ создаёт новый тип); `::=` создаёт новый тип и для встроенного имени запрещён.
- **⚠ Одна реализация на builtin-TypeId:** повторное `=` — `-Wbuiltin-override` (дефолт warning); первая
  реализация сохраняется. Зависимостей реализаций компилятор НЕ знает: нужность реализации определяется
  единым provider-gate по факту использования типа. `rational_openssl.src` НЕ грузится через `\std();`.
- **⚠ Методы builtin ШИРЕ ядрового интерфейса объявляются в `=`-теле модуля.** Дескрипторы builtin
  иммутабельны (`BuiltinTypeCore`), поэтому такие методы идут в per-instance overlay `MethodTable`
  (`addBuiltinExtraMethod`; `reset()` чистит). Ядро хранит только минимально достаточный интерфейс.
- **⚠ Строки ГЕНЕРИРУЮТСЯ из `string.src`** (внешнего `string.hpp` НЕТ): базис в СИНТАКСИСЕ задаёт базис,
  методы с телами становятся членами класса, привязки `%member` объявлений не эмитят. C++-имя остаётся
  `trust::StrChar`/`StrWide`; UTF-8 и `std::formatter<trust::StrChar>` — примитивы
  `@trust/string_support.hpp`. `swap` методом не объявлять (DSL-макрос `swap($a,$b)`); `StrWide.c_str/data`
  невыразимы (CString = `const char*`).

## Relations

- `types` (критерии встроенности, overlay), `stdlib/core` (доставка единым пакетом), `runtime`
  (рантайм-примитивы), `semantic` (provider-gate — `pipeline`).
