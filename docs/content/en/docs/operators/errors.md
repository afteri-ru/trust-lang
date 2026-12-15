---
title: Return, throwing and error handling
tags: [operators, errors, control-flow]
weight: 50
---

A sequence of statements ([code block](../syntax/#block)) can be terminated early at any point by a
**control transfer**. The kind is given by the symbol spelling:

| Kind | Form | Analog | C++ |
|---|---|---|---|
| return | `%| value |%` (with a name) | `return` | `return` / `co_return` |
| throw | `%| value |%` (no name) | `throw` | `throw` |
| rethrow | `%|%` | rethrow | `throw;` |
| loop exit | `|>|` | `break` (forward, out of the loop) | `break` |
| to loop start | `|<|` | `continue` (backward, to the start) | `continue` |

The transfer is a single operator `%| value |%`: if a **name** (the function/method label) is
given, it is a return from the function; without a name it raises a **native** C++ exception (`throw`).
A named transfer with no value (`%| _ |%`) is an empty (void) return; an unnamed transfer with no value
is an error (a throw cannot be empty). To rethrow the current exception (C++ `throw;`) use the dedicated
marker `%|%` (DSL `throw;`), allowed only inside a `catch` branch.

- **Coroutines** — yield `|^| v |^|` and await `|*| a |*|` (an operation on an awaitable/coroutine).
  A function is a coroutine via its **attribute** `@[coroutine@]`, so `return` in a coroutine is
  translated to `co_return` (there is no separate marker).

## Named transfer: local jump and return {#named}

Named [code blocks](../syntax/#block) act as local control-flow labels:

- `block |>|` — **break** by the label `block` (exit the block);
- `block |<|` — **continue** by the label (jump to the first instruction of the block).

The function body is a code block whose name equals the full function name. A return by the function
label returns the result from it (`func_name %| value |%`); the DSL equivalent is `return`.

## Catching exceptions (try/catch) {#catch}

Thrown exceptions are caught by the block `{| ... |}`, which wraps the body in a native
`try/catch`:

- `{| body |}` — catch exceptions (like `try { ... } catch (...) { }`);

The catch branches are given by the `catch` construct:

- `catch(:T)` — catch by type without binding;
- `catch(e:T)` — catch and bind the value to the local variable `e`;
- `catch(_)` / `catch(...)` — catch any exception not caught earlier.

> Typed exceptions are native C++ classes deriving from `:std::exception` (`std::exception`) or the base
> `Error` (`std::runtime_error`). Catching by a base type also catches subtypes (C++ inheritance).

```trust
try {
    %| :Error("boom") |%;
} catch(e:Error) {
    @print("{}\n", e.message());
};
```

## `try` value (try as an expression) {#try-expr}

`try` may appear on the right-hand side of an assignment; then its value is written to the target: the
success path yields the value of the `try` body's tail, the exception path yields the value of the
tail of the corresponding `catch` branch (or a synthesized branch if there are no explicit `catch`
branches — the caught exception):

```trust
r := try { f(); } catch(e:Error) { 0; };   # the value of f(), or 0 on exception
```

## The `finally` block {#finally}

After `try`/`catch`/`else` a `finally` block may be given; it runs on **any** exit from the
try-construct — normal, `return`, `throw` or a named jump. In the base syntax the marker is `-->`
**after** the block; the DSL form is `finally { ... }`:

```python
try { A } catch(e:Error) { B } finally { C };
try { A } finally { C };
```

`finally` differs from `else` by its first token: `else` is `,[...] -->`, `finally` is `-->`.
`return`/`throw`/`break`/`continue` are forbidden in a `finally` body: an RAII guard cannot correctly
perform an outer transfer, and a throw from a destructor during an active exception leads to
`std::terminate`.

## Typed errors (`throw`, `Error`) {#typed}

`throw e` is the DSL form of `%| e |%`; `throw;` without an operand is a rethrow of the current
exception (C++ `throw;`). The value is thrown **as is** (native type): the operand type MUST be an
exception (`:Error`/`:std::exception` or a subtype), otherwise it is an error.

The base error type `Error` (built-in, derives from `:Exception`/`:std::exception`, in C++ — `std::runtime_error`):
methods `what()` (C string `@[reftype("ptr")@] Char^`, like C++ `const char* what() const noexcept`), `message()`
(text `StrChar`) and `code()` (numeric code). Runtime safety checks (overflow,
bounds, `nullptr`, expired weak/empty `shared`) throw `trust::Error` and are caught by `catch(e:Error)`
(as well as `catch(:std::runtime_error)`/`catch(:Exception)`/`catch(_)`). The `:Exception` (`:std::exception`) base has
`what()`; `catch(e:Exception)` catches `:Error` by subtype. User errors derive from `Error`.

```python
throw :Error("boom", 7);
try {
    risky();
} catch(e:Error) {
    @print("{} ({})\n", e.message(), e.code());
};
```

**`@assert`/`@verify` vs `throw`.** `@assert`/`@verify` are **fatal** checks: a violation aborts the
program (`abort`) and is NOT caught by `try`/`catch`. `throw` (and `%| e |%`) is an ordinary
**catchable** exception. Use `@assert` for invariants, `throw` for error handling.

## See also

- [Context manager `with`](../operators/with/) — RAII and resource release on block exit.
- [Concurrency and asynchrony](../safety/concurrency/) — coroutine operations
  (`|^| v |^|` → `co_yield`, `|*| v |*|` → `co_await`, return in an `@[coroutine@]` function → `co_return`;
  DSL — `@co_yield`/`@co_await`/`@co_return`).
- DSL equivalents (`return`, `throw`, `break`, `continue`) — [Keyword syntax (DSL)](../syntax/macros/).
