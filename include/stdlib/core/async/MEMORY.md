# MEMORY.md

> scope: include/stdlib/core/async
> role: persistent-memory
> last_reviewed: 2026-12-02
> review_period: 30

## Architecture

Async-слой стандартной библиотеки (header-only, C++): `generator.hpp` (`trust::SyncGenerator<T>`,
`trust::AsyncGenerator<T>`), `mutex.hpp`, `task.hpp`, `thread_pool.hpp`, `cancellation.hpp`
(`OperationCancelled`/`CancelState`), `when.hpp` (`trust::when_all`/`when_any`). Часть пакета
`share/trust/stdlib.trust` (третий слой — заголовки из `include/runtime/trust`; этот каталог — stdlib-слой).

## Facts and invariants

- **⚠ `SyncGenerator<T>` реализован на `<coroutine>`:** `std::generator` недоступен в GCC 13
  (дефолтный `c++` для сгенерированных программ), поэтому используется собственная реализация.
- **⚠ `-pthread` приходит с загруженным stdlib:** async-заголовки входят в umbrella `std.hppt`
  (`\std();`), поэтому `-pthread` есть у любой stdlib-программы (см. `[[link.headers]]`).
- **⚠ `AsyncPool` — исполнитель на `std::execution` (stdexec), движок в `trust-runtime`:** заголовок
  `thread_pool.hpp` — только объявление `AsyncPool` + `ScheduleAwaiter` (без stdexec), а движок
  (`exec::static_thread_pool`, fire-and-forget `schedule|then(resume)`) скомпилирован в
  `src/runtime/thread_pool_engine.cpp` (`trust-runtime`). Так stdexec не попадает в генерируемые
  build-каталоги; `[[link.headers]]` тянет `trust-runtime` + `pthread`. Публичный контракт:
  `schedule()`, `current()`, `threadCount()`, отмена через `CancelState`.
- **⚠ Frame/awaitable/yieldable-метки объявлены здесь, в `async.src`:** `@[coroutine(awaitable)@]` у
  `AsyncTask` (`operator co_await`) и `@[coroutine(yieldable)@]` у `AsyncGenerator`/`SyncGenerator`
  (`yield_value` у promise). Три факта независимы: frame-тип с протоколом (`FrameProtocol`: `SingleValue` —
  `co_return`, `Sequence` — `co_yield`) сам по себе НЕ awaitable (генераторы), поэтому `co_await` генератора
  и `co_yield` в `AsyncTask` диагностируются семантикой, а не сборкой артефакта. Методы-awaiter'ы
  (`schedule`/`lock`) возвращают builtin `Awaitable` (ожидание без результата) — ожидаемость без
  frame-типа. Метод нативного класса объявляется с ВЕДУЩЕЙ точкой (`.lock()`): без неё
  член не регистрируется в MethodTable. `sync_wait` — generic native import (единственный вход запуска
  задачи из не-корутинной функции). Потребление `AsyncGenerator::next()` — C++-API (`Task<optional<T>>`),
  в `.src` не объявляется (`Optional<T>` в stdlib-модулях не используется).
- **⚠ Отмена — одно состояние на дерево задач:** `Task::promise_type` несёт `CancelStatePtr`;
  `Awaiter::await_suspend` наследует состояние потребителя (detection через
  `requires { p.cancelState(); }`), при уже запрошенной отмене ребёнок НЕ стартует. Ожидающие
  `AsyncMutex`/`AsyncPool` читают то же состояние: отменённый ожидающий не получает владение
  мьютекса (иначе блокировка потерялась бы) и не исполняет работу пула. Отмена всегда видна как
  `OperationCancelled` — silent-завершения нет.
- **⚠ Два набора комбинаторов — разная семантика запуска:**
  * операторы `|**|`/`|***|` (`async/when.hpp`) шедулера не имеют: задачи ЛЕНИВЫЕ (стартуют при
    `co_await`) и ожидаются ПОСЛЕДОВАТЕЛЬНО (`when_all` — все, `when_any` — первый успешный по порядку;
    остальным `requestStop()`); `when.hpp` — точка РАСШИРЕНИЯ на шедулер (сейчас не подключён);
    результаты операторов в язык не выносятся.
  * методы `AsyncPool::when_all`/`when_any` (`thread_pool.hpp`) — СТРУКТУРНЫЙ параллелизм: каждая задача
    стартует отдельным драйвером на воркере пула; потребитель возобновляется только после завершения ВСЕХ
    (в `when_any` проигравшим `requestStop()`, но они ДОжидаются — работающий кадр не разрушается).
  * Внутренний инвариант join-а: потребитель возобновляет последний завершившийся драйвер строго ПОСЛЕ
    того, как awaiter реально приостановился (`JoinState::active`), иначе был бы возобновлён живой кадр.
  * `when_any` без победителя НЕ глотает провал: бросает первую ошибку задачи, а если все отменены —
    `OperationCancelled`; при наличии победителя исход проигравших игнорируется.

## Decisions

## Relations

- `include/stdlib/core/MEMORY.md` (общий контракт stdlib), `runtime/trust` (заголовки контракта представления).
