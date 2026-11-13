# Потоки, async, `with` и унификация исполнения: остаток ограничений

> status: backlog — будущая задача (согласована отдельно; реализация НЕ входит в текущую задачу)
> area: stdlib / runtime / semantic / transpiler / docs
> источник: `docs/content/ru/docs/safety/concurrency.md`, `docs/content/ru/docs/operators/with.md`,
> `include/stdlib/core/thread.hpp`, `include/stdlib/core/async/thread_pool.hpp`

## Контекст

Фабрики потока переведены на generic-статические методы `ThreadJob::create`/`createGuarded`
(реализовано ранее). Сейчас в stdlib два независимых примитива потока:

- `@stdlib/thread.hpp` (`trust::PThread`/`ThreadJob`) — низкоуровневый примитив на сыром POSIX `pthread`
  (RAII-хендл, изоляция `void*` на границе `pthread_create`);
- `@stdlib/async/thread_pool.hpp` (`trust::ThreadPool`) — исполнитель корутин на `std::thread`/`std::mutex`/
  `std::condition_variable`.

Архитектурное решение (зафиксировано): **потокобезопасные примитивы остаются на pthread**, а
**унификация async- и thread-воркеров** выполняется на базе C++26 `std::execution` (senders/receivers) —
по мере готовности реализации в тулчейне.

## Языковые ограничения потоков/async/`with`

- языковой интерфейс итерации `SyncGenerator<T>` (`begin`/`++`); `AsyncGenerator<T>` только через
  объявленный `next()` — `concurrency.md:147-148`;
- корутинные лямбды (у лямбды нет носителя атрибута `@[coroutine]`) — `concurrency.md:149`;
- контроль «все пути возвращают значение» (отсутствие `co_return` обнаруживается только сборкой
  C++-артефакта) — `concurrency.md:150`;
- `with`: формы `&`/`&?`/`&&`, параметр `__timeout__`, межпотоковая синхронизация, тип `:Thread` —
  `operators/with.md:67-68`.

## Унификация исполнения на C++26 `std::execution`

- единая модель исполнения (`scheduler`/`sender`) поверх pthread-примитива;
- перевод исполнителя корутин (`ThreadPool`, `co_await pool.schedule()`) на `std::execution` `scheduler`
  без изменения языкового контракта `@[thread]`/`@[thread_safe]`;
- выравнивание `when_all`/`when_any` и отмены (`CancelState`) с `std::execution` (completion signatures,
  `set_stopped`), если это сохранит текущую семантику `OperationCancelled`.

## DoD (будущей задачи)

- `make build` без ошибок; `timeout 900 make test` — 100%.
- Каждое снятое ограничение — с тестом; docs ru/en + MEMORY.
- Единый путь исполнения async/thread-воркеров; pthread-примитив остаётся фундаментом.
- Языковой контракт `@[thread]`/`@[thread_safe]` не меняется (проверки — `semantic/ref/thread_check`).

## Границы

- Не входит в текущую задачу.
- Не менять контракт реализованных потоков/корутин/комбинаторов и pthread-примитивов
  (`ThreadJob`/`PThread`/`ThreadAttributes`).
- Зависимость от готовности `std::execution` в целевом тулчейне — предмет отдельной проверки.