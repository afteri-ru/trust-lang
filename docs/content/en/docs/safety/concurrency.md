---
title: Multithreading and asynchrony
tags: [concurrency, thread, async]
description: >
    Multithreading and asynchrony: the concept and implementation status
weight: 75
draft: true
---

## Model of multithreaded and asynchronous programming {#model}

Multithreaded and asynchronous programming serves to increase the performance of one application
and to fully use computing resources. The choice of model depends on the load type:

- **CPU-bound** — processor load: multithreading fits (the OS switches threads);
- **I/O-bound** — waiting for data: asynchrony on coroutines fits, where switching
  happens only at wait points.

## Asynchrony and coroutines {#coroutines}

Asynchronous code keeps the linear structure of an algorithm without callbacks: a function
returning an Awaitable object suspends when there is no data and resumes later.
To distribute tasks across cores, `:AsyncTask`/`:AsyncPool` are provided.

## Data synchronisation {#synchronization}

The reference model provides access to shared data ([Memory](../safety/memory/)): capturing a
reference synchronises access to the object.

## Library async layer {#async-layer}

The types are declared by the `async.src` module and available through the umbrella `\\std();`:

| TrustLang | C++ | Purpose |
|---|---|---|
| `AsyncTask<T>` | `trust::Task<T>` | lazy task; started on `co_await` or by `sync_wait` |
| `AsyncGenerator<T>` | `trust::AsyncGenerator<T>` | pull generator; `next()` → `Task<std::optional<T>>`, a single consumer |
| `SyncGenerator<T>` | `trust::SyncGenerator<T>` | synchronous pull generator; iterator (`begin/++`), the producer resumes inline |
| `AsyncPool` | `trust::AsyncPool` | thread pool; `co_await pool.schedule()` resumes the coroutine on a worker |
| `AsyncMutex` | `trust::AsyncMutex` | asynchronous mutex with FIFO waiting |

`trust::sync_wait(task)` blocks the current thread until the task completes and propagates its exception;
it must not be called on an `AsyncPool` worker (the worker would be blocked).

Headers — `@stdlib/async/*.hpp` (standard C++ only: `<coroutine>`, `<thread>`, `<mutex>`,
`<condition_variable>`, `<stop_token>`). The `AsyncPool` executor (`trust::AsyncPool`) is implemented on
C++26 `std::execution` (the NVIDIA/stdexec reference implementation); its engine is compiled into
`trust-runtime`, so the stdlib headers stay free of third-party includes, and generated programs
link `trust-runtime`. The async headers are part of `\\std();` (the umbrella
`std.hppt`), so `-pthread`/`-lpthread` are present in the `build.conf` of any program
that includes `\\std();`; `--no-stdlib` removes the stdlib root and these flags.

## Cancellation and combinators {#cancellation}

Cancellation is cooperative: the root task state (`CancelState`) is inherited by child tasks on
`co_await`, and a wait always sees cancellation as an explicit `OperationCancelled` error (no "silent"
completion). A cancelled task **does not start**, a cancelled waiting `AsyncMutex` does not acquire
ownership, and cancelled pool work is not executed.

| Form | Meaning |
|---|---|
| `\|**\| (a, b)` | `when_all`: wait for ALL tasks |
| `\|***\| (a, b)` | `when_any`: the first IN ORDER to complete successfully (waiting is sequential, no scheduler); the rest are cancelled |
| `catch(:OperationCancelled)` | explicit cancellation catch |

The combinators are operators of a `@[coroutine@]` function; the implementation is a library awaitable
(`@stdlib/async/when.hpp`) with a replacement point for a third-party scheduler.

### Structured parallelism: pool methods {#pool-combinators}

Tasks can be started on the pool and awaited as a single whole by `AsyncPool` methods:

| Form | Meaning |
|---|---|
| `co_await pool.when_all(a, b)` | all tasks start on pool workers in parallel; waiting — after ALL complete; the first error is propagated at the wait point |
| `co_await pool.when_any(a, b)` | the first SUCCESSFULLY completed is chosen, the losers get `requestStop()`, but waiting — after ALL complete (a running frame is not destroyed) |

The arguments are task values (passed by move): at the call site it is convenient to create them as temporaries
(`pool.when_all(one, two)`); a named task is passed with a move expression `(a :=: _)` or `@move(a)`
(`std::move(a)` is generated). The pool must outlive all started tasks. If no `when_any` task
completes successfully, this is not a "silent success": the first error is thrown (or `OperationCancelled` if all were cancelled).

## POSIX threads (pthread) {#threads}

The thread layer is the `thread.src` module (available via the umbrella `\\std();`), the implementation is the header
`@stdlib/thread.hpp` (standard C++ + POSIX `pthread`). Thread and synchronization types are **trust identity by design**: they are implemented by the language means (`@[thread@]` contract, access policies, `ThreadJob` error delivery), not as a separate std class. Launching is split into two orthogonal parts:

- the **thread job** (`ThreadJob`) is assembled by the static member factories `ThreadJob::create` /
  `ThreadJob::createGuarded`: they are generic methods, and the body type `F` with the argument pack `T...`
  are inferred at the call itself;
- the **launch** is a static class member: `PThread::spawn(job[, attrs])`.

The `void*` C-API boundary of `pthread_create` is hidden in the C++ layer; the body arguments are typed.

| TrustLang | C++ | Purpose |
|---|---|---|
| `ThreadJob` | `trust::ThreadJob` | a task instance: body + error delivery policy |
| `ThreadJob::create(fn, args...)` | `trust::ThreadJob::create<F, Args...>` | build a task; the body result — `Void` |
| `ThreadJob::createGuarded(fn, on_error, args...)` | `trust::ThreadJob::createGuarded<F, H, Args...>` | a task with a body error handler |
| `PThread` | `trust::PThread` | RAII handle: `join()`, `detach()`, `joinable^`; `PThread::spawn(...)` |
| `ThreadAttributes()` | `trust::ThreadAttributes` | creation parameters: `stackSize`, `name`, `detached` |

```trust
\\std();
@[thread@]
body(p: @[reftype("shared", AccessMutex)@] Int32): Void := {
    *p = 42;
};

@main():Int32 := {
    d : @[reftype("shared", AccessMutex)@] Int32 := 0;
    a : ThreadAttributes := ThreadAttributes();
    a.name("worker");
    t : PThread := PThread::spawn(ThreadJob::create(&body, d), a);
    t.join();
    return 0;
};
```

The body is passed as an **explicit function reference** (`& name`) or a lambda. `@[thread@]` marks
the thread safety of a function/method (regardless of the return type); pthread boundary requirements
are imposed **at the launch point**: the body result must be `Void` (the result is not delivered
through `pthread_join`), the parameters are `value`, or `shared`/`weak` with a synchronising access
policy or with a type marked `@[thread_safe@]` at its definition; raw/native references
(`ref`/`ptr`/`rref`) and `unique` across the pthread boundary are **forbidden** (a silent copy of the
reference/lifetime). The launch target must be thread-safe: without a proven `@[thread@]`
the launch gives `-Wthread-unsafe-launch` (Error by default).

The body of a thread-safe function must not access **external** variables (program storage,
receiver fields, reference arguments) without a thread-safety marker: `@[const@]`,
`shared`/`weak` with a synchronising policy, `thread_local`, or a type/declaration/field/reference
parameter marked `@[thread_safe@]` are allowed (on a reference parameter the marker is self-sufficient — a separate
type marker is not required). A violation is `-Wthread-external-access` (Error by default). A call
to a function/method without a proven `@[thread@]` (manual or automatic) is
`-Wthread-unsafe-call` (Error by default). Thread safety is **inferred automatically** from the body
and transitive calls; an automatically set `@[thread@]` carries `manual=false` and
is given to functions/methods/lambdas but not to templates (a generic body is not an instantiation contract),
not to `@[virtual@]`/`@[override@]`, not to constructors/destructors, not to coroutines and not to `main`. Therefore a call to such a callee without a manual
`@[thread@]` is unproven; a call to a virtual method (dynamic implementation) is always unprovable.
A contradictory manual `@[thread@]` is **not removed** (user code is inviolable): the compiler
issues a diagnostic (Error by default), and the caller trusts the contract.

### Error delivery (orthogonal to access synchronisation) {#error-delivery}

An exception in the body **does not terminate the process**: it is caught in the thread, saved and
re-thrown at the `join()` point, where the language can catch it with a typed `catch`.
`ThreadJob::createGuarded` calls `on_error()` **inside the thread**; the handler is a function/lambda **without
parameters** with the result `Void`. An exception of the handler itself is saved and delivered
to `join()` as well.

`detach()` and `ThreadAttributes.detached()` are allowed only for a guarded task: otherwise the body error
would be lost (an explicit error, without silent loss). On destruction in a joinable state, `PThread`
terminates the program with an explicit error.

### Thread attributes {#thread-attributes}

- `@[thread@]` — **thread safety** of a function/method/lambda (allowed on methods; unrelated to the
  return type), or a **launch parameter** through which the body is passed.
- `@[thread_safe@]` — a **type marker at its definition** (`@[thread_safe@] Safe ::= :Class{...}`) or
  a declaration/field/reference parameter marker: access to such an object is safe from a thread.
- The body error handler (`ThreadJob::createGuarded`) is also a `@[thread@]` parameter and is checked as
  a thread body at the launch point; "0 arguments" is ensured by C++ `static_assert` (there is no separate attribute).

An access policy (`AccessMutex`/`AccessRwMutex`) is a **checkable type fact**; `@[thread_safe@]` is
a programmer's explicit commitment (the compiler does not prove it). Both ways are admissible and orthogonal
to error delivery. `-pthread` is present when stdlib is connected (`\\std();`), see the async layer section.

Thread-safety primitives are implemented on POSIX pthread; the coroutine executor (`AsyncPool`)
is implemented on C++26 `std::execution` (scheduler/sender; the NVIDIA/stdexec reference implementation).
The executor engine is compiled into `trust-runtime`, so a single execution model is used
for async workers, while pthread primitives remain the foundation of threads; the language contract
`@[thread@]`/`@[thread_safe@]` does not change.

## Status {#status}

The coroutine marker is the attribute `@[coroutine@]`: on a **function** it makes the body a coroutine body, on
a **type/template** it declares a frame type (its instances are the return of a coroutine function; an operand of
`co_await` becomes an instance only with the `awaitable` capability, and a value stream — with `yieldable`).
The frame type is declared explicitly (`f: AsyncTask<T>` / `AsyncGenerator<T>` /
`SyncGenerator<T>`); `@[coroutine@] f: Int32` is an error (no frame type). `|*| v |*|` is the `co_await`
expression (the result is the element type of the frame type), `|^| v |^|` → `co_yield`, a return in a
`@[coroutine@]` function → `co_return`; `await`/`yield` outside `@[coroutine@]` is an error. Implemented:
`when_all`/`when_any`, cancellation (`OperationCancelled`), awaitable type markers (`@[awaitable@]`,
builtin `Awaitable` for awaiter objects without a result).

Current implementation limitations:

- the results of `when_all`/`when_any` are not exposed to the language: they are statements, not expressions;
- `SyncGenerator<T>` is available only on the C++ side: there is no language-level iteration interface (`begin`/`++`)
  yet; `AsyncGenerator<T>` is consumed through a declared `next()`;
- coroutine lambdas are not supported (a lambda has no carrier for the `@[coroutine@]` attribute);
- the "all paths return a value" check is not implemented: a missing `co_return` is discovered
  when the C++ artifact is built.
