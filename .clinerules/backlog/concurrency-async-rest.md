# Потоки, async, `with`: остаток ограничений (исполнитель уже на stdexec)

> status: backlog — будущая задача (согласована отдельно; реализация НЕ входит в текущую задачу)
> area: stdlib / semantic / transpiler / docs
> источник: `docs/content/ru/docs/safety/concurrency.md`, `docs/content/ru/docs/operators/with.md`,
> `include/stdlib/core/thread.hpp`, `include/stdlib/core/async/thread_pool.hpp`,
> `src/runtime/thread_pool_engine.cpp`

## Контекст (актуальное состояние)

В stdlib два ортогональных примитива потока:

- `@stdlib/thread.hpp` (`trust::PThread`/`ThreadJob`/`ThreadAttributes`) — низкоуровневый примитив на
  сыром POSIX `pthread` (RAII-хендл, изоляция `void*` на границе `pthread_create`); источник запуска —
  generic-статические `ThreadJob::create`/`createGuarded`;
- `@stdlib/async/thread_pool.hpp` (`trust::AsyncPool`) — исполнитель корутин; **уже реализован на C++26
  `std::execution`** (референсная реализация NVIDIA/stdexec, вендоренная в `contrib/stdexec`: `trust_stdexec`).

## Остаток ограничений (предмет будущей задачи)

Языковая поверхность потоков/async/`with` (реализация на stdexec уже есть, эти пункты — языковые):

- языковой интерфейс итерации `SyncGenerator<T>` (`begin`/`++`); `AsyncGenerator<T>` только через
  объявленный `next()` — раздел «Статус» в `docs/content/ru/docs/safety/concurrency.md`;
- результаты `when_all`/`when_any` в язык не выносятся: это операторы, а не выражения (в т.ч. методы пула
  возвращают `Awaitable` без результата) — раздел «Статус» в `docs/content/ru/docs/safety/concurrency.md`;
- корутинные лямбды (у лямбды нет носителя атрибута `@[coroutine]`) — раздел «Статус» в
  `docs/content/ru/docs/safety/concurrency.md`;
- контроль «все пути возвращают значение» (отсутствие `co_return` обнаруживается только сборкой
  C++-артефакта) — раздел «Статус» в `docs/content/ru/docs/safety/concurrency.md`;
- `with`: формы `&`/`&?`/`&!`, параметр `__timeout__`, межпотоковая синхронизация, типы `:Class`/`:Thread` —
  раздел «Статус реализации» в `docs/content/ru/docs/operators/with.md`;
- **`$$` зарезервирован, не реализован (значение не выбрано).** Символ распознаётся
  (`ident_name.cpp` / `ident_name.hpp`: `is_parent()`), но семантика не разрешается. Доступ к текущей
  единице исполнения (отмена/контекст) — отдельная будущая задача; при выборе значения метод
  `is_parent()` подлежит переименованию под фактическую семантику.

Опционально (согласовать отдельно, только если сохранит текущую семантику): выравнивание
`when_all`/`when_any` и отмены (`CancelState`) с `std::execution` (completion signatures, `set_stopped`).
Сейчас отмена остаётся на `std::stop_source`/`OperationCancelled` — это осознанно, чтобы не менять
наблюдаемую семантику комбинаторов.

## DoD (будущей задачи)

- `_build/trust-build.sh` без ошибок; `timeout 900 _build/trust-build.sh --target run_tests` — 100%.
- Каждое снятое ограничение — с тестом; docs ru/en + MEMORY.
- Языковой контракт `@[thread]`/`@[thread_safe]` не меняется (проверки — `semantic/ref/thread_check`).

## Аналоговые возможности других языков (C# async / Rust tokio / Kotlin coroutines / Go / Trio — ориентир)

Перечислено как устоявшийся стандарт зрелых async-моделей; служит приоритизацией будущих работ.

- таймеры и ожидание: `sleep`, `timeout(task, d)`, `select`/`race` (первый завершившийся, включая отмену);
- каналы/очереди (модель Go/tokio): `mpsc`/`oneshot`/`broadcast` — основа producer-consumer;
- структурный параллелизм как scope (task groups / Kotlin `coroutineScope` / C++26 `std::execution::bulk`),
  а не только методы пула;
- примитивы синхронизации : `AsyncRwLock`, семафоры, `Barrier`/`WaitGroup` (Go), источник
  `CancellationToken` в языке должны быть реализованы согласно единого API Locker
- политики повторной доставки/`retry`/`backoff`; `spawn`/`detach` задач; `join` с агрегацией результатов;
- выравнивание с C++26 `std::execution`: completion signatures, `set_stopped` (сейчас отмена на
  `std::stop_source`/`OperationCancelled` — осознанно).

## Границы

- Не менять контракт реализованных потоков/корутин/комбинаторов и pthread-примитивов
  (`ThreadJob`/`PThread`/`ThreadAttributes`) и исполнителя `AsyncPool` (уже на stdexec).
- Пин stdexec v0.11.0 (вендоринг — `cmake/vendor_deps.cmake`); обновление версии — предмет отдельной проверки.