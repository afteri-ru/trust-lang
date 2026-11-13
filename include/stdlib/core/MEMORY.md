# MEMORY.md

> scope: include/stdlib/core
> role: persistent-memory
> last_reviewed: 2026-11-22
> review_period: 30

## Architecture

Стандартная библиотека — СУЩНОСТИ на механизмах языка: `.src` на TrustLang + C++-заголовки: единый пакет
`share/trust/stdlib.trust`. Распаковка — `<build>/stdlib`; `build.conf` даёт `-Istdlib -Istdlib/include`.
Реализации builtin и библиотечные классы грузятся ЯВНО: зонтичный `std.src` (`\std();`) грузит
`builtin/*.src` и реэкспортирует `iterator`/`async`; `dsl.src` — отдельно (`loadDslMacros`). Детали
реализаций builtin — `builtin/MEMORY.md`, async-слой — `async/MEMORY.md`.

## Facts and invariants

- **Stdlib — НЕ категория типов:** реализации предобъявленных builtin (`stdlib/builtin/*.src`) используют
  `=` (НЕ создают тип; `::=` создаёт новый); критерий встроенности — `types`. Одна реализация на
  `TypeId`; повтор — `-Wbuiltin-override`. Provider-gate — `pipeline` до HIR.
- **⚠ Реализации builtin и библиотечные классы подключаются ЯВНО:** `\std();`; `--stdlib` = корень stdlib
  в путях ПОИСКА модулей, `--no-stdlib` его убирает. Prelude-загрузки реализаций нет.
- **⚠ Префиксы НЕ смешиваются:** `@trust/…` — рантайм-примитивы; `@stdlib/…` — стандартная библиотека;
  оба — из `stdlib.trust` через `-Istdlib/include`.
- **⚠ Типы-обёртки `trusted-cpp`/`trusted-cpp-sync`/`resource`/`outcomes` живут ЗДЕСЬ**
  (`include/stdlib/core/*.hpp`), публикуются `@stdlib/<h>.hpp`.
- **⚠ Рантайм-типы реализуются корневыми модулями `mem`/`exceptions`:** `\mem();` —
  Access*/AccessShared/StaticUnique/FreeDeleter/FileDeleter; `\exceptions();` — StdException +
  OutcomeAny/OutcomePlus/OutcomeMinus (оба грузит `\std();`). Кодоген-инъектируемые типы (ref-виды,
  `try`) требуют их явной загрузки.
- **⚠ Собственные ошибки C++-реализаций stdlib — `trust::OutcomeMinus`** (`: OutcomeAny`,
  `std::runtime_error`): ловится и TrustLang, и C++; std-протокольные `std::bad_alloc`/`bad_any_cast`/
  `format_error` остаются std.
- **Заменяемые реализации:** дефолт — `\std();` (`builtin/rational.src`); альтернатива —
  `stdlib/builtin/rational_openssl.src` явным модулем ВМЕСТО `\std();`.
- **⚠ `:Tensor` — Core-тип:** предобъявлен в `types`, реализация — провайдер `tensor.trust`.
- **⚠ `@[borrowed]` на КЛАССЕ наследуется производными типами** (`Iterator<T>`, `Box<Int32>`) — методы
  не помечать.
- **⚠ Итераторы:** `Iterator<T>` ↔ `trust::Iterator<T>`; корутинные источники — `SyncGenerator`/
  `AsyncGenerator` (`async/MEMORY.md`). Async-слой (`trust::async`): `#include`/`-pthread` ON-USE по
  `[[link.headers]]`.
- **⚠ ПОТОКИ POSIX:** модуль `thread.src` (`ThreadJob`, `ThreadAttributes`, `PThread`) + заголовок
  `thread.hpp`; контракт `@[thread]`/`@[thread_safe]` и эффекты тела — владелец
  `semantic/ref/thread_check`; `-pthread` приходит с загруженным stdlib.

## Decisions

- Раскладку архива описывает сам манифест `trust.toml`; система сборки передаёт только каталог пакета
  и путь архива.
- **⚠ Потоки: примитивы — pthread, воркеры — C++26 `std::execution` (целевая модель):** унификация
  async- и thread-воркеров привязана к готовности тулчейна; языковой контракт `@[thread]` не меняется.

## Relations

- `runtime`, `types`, `package`, `trust`, `semantic/ref`; детали — `builtin/MEMORY.md`, `async/MEMORY.md`.
