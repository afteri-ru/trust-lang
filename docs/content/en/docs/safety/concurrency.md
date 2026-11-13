---
title: Multithreading and asynchrony
tags: [concurrency, thread, async]
description: >
    Multithreading and asynchrony: concept and implementation status
weight: 75
# draft: true
---

## Model of multithreaded and asynchronous programming

Multithreaded and asynchronous programming serve to increase the performance of a single application
and the completeness of using computing resources. The choice of the model depends on the type of load:

- **CPU-bound** — processor load: multithreading is suitable (thread switching is performed by the OS);
- **I/O-bound** — waiting for data: asynchrony on coroutines is suitable, where switching
  occurs only at the moments of waiting.

## Asynchrony and coroutines

Asynchronous code preserves the linear structure of the algorithm without callback functions: a function
returning an Awaitable object suspends when there is no data and resumes later.
To distribute tasks across cores, `:AsyncTask`/`:AsyncPool` are provided.

## Data synchronization

Access to shared data is provided by the reference model ([Memory](../safety/memory/)): capturing
a reference synchronizes access to the object.

## Library async layer {#async-layer}

The types are declared by the `async.src` module and are available through the umbrella `\std();`:

| TrustLang | C++ | Purpose |
|---|---|---|
| `AsyncTask<T>` | `trust::Task<T>` | lazy task; starts on `co_await` or `sync_wait` |
| `AsyncGenerator<T>` | `trust::AsyncGenerator<T>` | pull generator; `next()` → `Task<std::optional<T>>`, single consumer |
| `SyncGenerator<T>` | `trust::SyncGenerator<T>` | synchronous pull generator; iterator (`begin/++`), producer resumes inline |
| `AsyncPool` | `trust::ThreadPool` | thread pool; `co_await pool.schedule()` resumes the coroutine on a worker |
| `AsyncMutex` | `trust::AsyncMutex` | async mutex with FIFO waiting |

`trust::sync_wait(task)` blocks the current thread until the task completes and rethrows its
exception; it must not be called on a `ThreadPool` worker (the worker would be blocked).

The headers live in `@stdlib/async/*.hpp` and use standard C++ only (`<coroutine>`, `<thread>`,
`<mutex>`, `<condition_variable>`, `<stop_token>`). The async headers are part of `\std();`
(the umbrella `std.hppt`), so `-pthread`/`-lpthread` appear in `build.conf` of any program that
loads `\std();`; `--no-stdlib` removes the stdlib root and those flags.

## Cancellation and combinators

Cancellation is cooperative: the root task state (`CancelState`) is inherited by child tasks at
`co_await`, and a wait always observes cancellation as the explicit `OperationCancelled` error
(never a silent completion). A cancelled task **does not start**, a cancelled `AsyncMutex` waiter
**does not receive ownership**, and cancelled pool work is not executed.

| Form | Meaning |
|---|---|
| `\|**\| (a, b)` | `when_all`: wait for ALL tasks |
| `\|***\| (a, b)` | `when_any`: the first successfully completed task IN ORDER (sequential awaiting, no scheduler); the rest are cancelled |
| `catch(:OperationCancelled)` | explicit cancellation handling |

Combinators are operators of an `@[coroutine@]` function; the implementation is the library awaiter
(`@stdlib/async/when.hpp`) with a replacement point for an external scheduler.

## POSIX threads (pthread) {#threads}

The threading layer is the `thread.src` module (available through the umbrella `\std();`), implemented
by the `@stdlib/thread.hpp` header (standard C++ + POSIX `pthread`). Launching is split into two
orthogonal parts:

- a **thread job** (`ThreadJob`) is assembled by the static member factories `ThreadJob::create` /
  `ThreadJob::createGuarded`: these are generic methods, so the body type `F` and the argument pack
  `T...` are deduced at the call itself;
- **launch** is a static class member: `PThread::spawn(job[, attrs])`.

The `void*` boundary of the `pthread_create` C API is hidden in the C++ layer; body arguments stay
typed.

| TrustLang | C++ | Purpose |
|---|---|---|
| `ThreadJob` | `trust::ThreadJob` | job instance: body + error-delivery policy |
| `ThreadJob::create(fn, args...)` | `trust::ThreadJob::create<F, Args...>` | assemble a job; the body must return `Void` |
| `ThreadJob::createGuarded(fn, on_error, args...)` | `trust::ThreadJob::createGuarded<F, H, Args...>` | job with a body error handler |
| `PThread` | `trust::PThread` | RAII handle: `join()`, `detach()`, `joinable^()`; `PThread::spawn(...)` |
| `ThreadAttributes` | `trust::ThreadAttributes` | launch attributes: `stackSize`, `name`, `detached` |

```python
\std();
@[thread]
body(p: @[reftype("shared", AccessMutex)@] Int32): Void := {
    *p = 42;
};

@main():Int32 := {
    d : @[reftype("shared", AccessMutex)@] Int32 := 0;
    a : ThreadAttributes := ThreadAttributes();
    a.name("worker");
    t : PThread := PThread::spawn(ThreadJob::create(&body, d), a);
    t.join();
    @return 0;
};
```

The body is passed as an explicit function reference (`& name`) or a lambda. It must return `Void`
(a pthread body result is not delivered) and accepts only `value`, or `shared`/`weak` with a
thread-safe access policy or a type marked `@[thread_safe]` at its definition; raw/native references
(`ref`/`ptr`/`rref`) and `unique` are rejected (silent aliasing loss/lifetime).

The body must not access **external** variables (program-storage or captures) without a thread-safety
marker: `@[readonly]`, `shared`/`weak` with a
synchronizing policy, or a type marked `@[thread_safe]` at its definition. A violation is the `-Wthread-external-access` diagnostic (**error**
by default). Calling a function without the `@[thread]`/`@[func_pure]`/`@[func_const]` contract is the
`-Wthread-unsafe-call` diagnostic (**warning** by default): the call's effect on shared state is not
proven.

### Error delivery (orthogonal to access synchronization)

A body exception **does not terminate the process**: it is caught in the thread, stored and rethrown
at the `join()` point, where the language may catch it with a typed `catch`. `ThreadJob::createGuarded`
calls `on_error()` **inside the thread**; the handler is a function/lambda **without parameters**
returning `Void`. An exception from the handler itself is stored and also delivered at `join()`.

`detach()` and `ThreadAttributes.detached()` are allowed only for a guarded job: otherwise the body
error would be lost (explicit error, never a silent loss). Destroying a `PThread` in the joinable
state terminates the program with an explicit error.

### Thread attributes

- `@[thread]` — a **thread body** (function) or the **launch parameter** carrying the body.
- `@[thread_safe]` — a **type marker at its definition** (`@[thread_safe] :Safe ::= ...`): a reference
  body parameter of that type is considered safe; on a parameter/variable annotation it is valid only
  for a type carrying this marker at its definition.
- The body error handler (`ThreadJob::createGuarded`) is passed through a `@[thread]` parameter and
  checked as a thread body; the "no arguments" contract is enforced by a C++ `static_assert`
  (there is no separate attribute).

An access policy (`AccessMutex`/`AccessRwMutex`) is a **checked fact of the type**;
`@[thread_safe]` is an explicit programmer obligation (not proven by the compiler). Both are
allowed and orthogonal to error delivery. `-pthread` is present when the stdlib is loaded
(`\std();`), see the async-layer section.

Thread-safety primitives are implemented on POSIX pthread; the coroutine executor (`ThreadPool`)
keeps its own implementation. The target model is a single execution base for async and thread
workers on C++26 `std::execution` (as the toolchain becomes ready); the `@[thread]`/`@[thread_safe]`
language contract does not change.

## Status

The coroutine marker is the `@[coroutine@]` attribute: on a **function** it makes the body coroutine,
on a **type/template** it declares a frame type (its instances are the return of a coroutine function;
an instance is a `co_await` operand only with the `awaitable` capability, and a value stream only with
`yieldable`). The frame type is declared explicitly (`f(): AsyncTask<T>` /
`AsyncGenerator<T>` / `SyncGenerator<T>`); `@[coroutine@] f(): Int32` is an error (no frame type).
`|*| v |*|` is the `co_await` expression (the result is the element type of the frame type),
`|^| v |^|` → `co_yield`, a return in an `@[coroutine@]` function → `co_return`; `await`/`yield`
outside `@[coroutine@]` is an error. `when_all`/`when_any`, cancellation (`OperationCancelled`) and
awaitable type marks (`@[awaitable@]`, the builtin `Awaitable` for awaiter objects without a result)
are implemented. The current list is in [Status](../status/).

Current implementation limits:

- `when_all`/`when_any` results are not exposed to the language: they are statements, not expressions;
- `SyncGenerator<T>` is available only on the C++ side: there is no language-level iteration interface
  (`begin`/`++`) yet; `AsyncGenerator<T>` is consumed through the declared `next()`;
- coroutine lambdas are not supported (a lambda has no `@[coroutine@]` attribute carrier);
- "all paths return a value" is not checked: a missing `co_return` is only discovered when the C++
  artifact is built.
