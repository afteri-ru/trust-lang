---
title: Return, throwing and handling exceptions
tags: [operators, errors, control-flow]
weight: 50
---

A sequence of commands (a [code block](../syntax/concept/#block)) can be terminated early anywhere by
**control transfer**. The kind is set by the symbol notation:

| Kind | Notation | C++ analogue |
|---|---|---|
| return by label | `name %\| value \|%` | `return` / `co_return` |
| exception (no label) | `%\| value \|%` | `throw value();` |
| rethrow | `%\|%` | `throw;` |
| loop exit | `\|>\|` | `break` (forward, out of the loop) |
| to the loop start | `\|<\|` | `continue` (backward, to the start) |

The unified control-transfer operator is `%\| value \|%`: if a **label name** is given (a named code block or a function/method name),
this generates the return operator. If no block label is given, a **native** C++ exception is thrown (`throw`).

## Named transfer: local jump and return {#named}

Named [code blocks](../syntax/concept/#block) can also act as local transfer-of-control labels:

- `block |>|` — **break** by the label `block` (exit the block);
- `block |<|` — **continue** by the label (jump to the first statement of the block).

The body of a function is also a named code block whose name matches the full function name. A "return" transfer by the
function label returns the result from it (`func_name %| value |%`) and corresponds to the ordinary `return`.

## Exception model {#model}

*TrustLang* exceptions are **native C++ exceptions**. The value is thrown "as is",
so its dynamic type and hierarchy are the C++ hierarchy. Three properties follow:

- **trust in C++**: an exception thrown by native C++ code is caught by a TrustLang `try`/`catch`
  block; an exception thrown from TrustLang is caught by an ordinary C++ `catch(...)` in the same type;
- **inheritance**: a `catch` by a base type catches subtypes, so catch branches are ordered from derived type to base type;
- **no wrappers**: a rethrow (`throw;`) does not wrap the exception and the original C++ type goes out.

```trust
\\std();
\\stdcpp\stdexcept();

MyErr ::= :std::exception {
    errCode: Int32 := 0;
    MyErr(c: Int32) := { errCode = c; };
};

fail(): Int32 := {
    throw MyErr(42);           # (DSL) same as `%| MyErr(42) |%`
};

@main(): Int32 := {
    try {
        fail();
    } catch(e: MyErr) {
        @print("caught {}\n", e.errCode);
    };
    return 0;
};
```

## Catching exceptions (try/catch) {#catch}

Thrown exceptions are caught by the `{| ... |}` block, which wraps the body in native `try/catch`:
Catch branches are given by the `catch` construct:

- `catch(:T)` — catch by type without binding;
- `catch(e:T)` — catch binding the value as the local variable `e`;
- `catch(_)` / `catch(...)` — catch any exception not caught earlier.

A catch by a base type catches subtypes (C++ inheritance), so branches go from the derived
type to the base type, and `catch(_)`/`catch(...)` is placed last:

```trust
\\std();
\\stdcpp\stdexcept();

@main(): Int32 := {
    try {
        throw std::runtime_error("boom");
    } catch(e:std::runtime_error) {
        @print("{}\n", e.what());
    } catch(e:std::exception) {
        @print("{}\n", e.what());
    } catch(_) {
        @print("other\n");
    } else {
        @print("else\n");
    };
    return 0;
};
```

In DSL form this looks familiar: `try { ... } catch(e:std::runtime_error) { ... } catch(_) { ... } else { ... };`.

### Throwing a native exception from TrustLang {#native-throw}

`throw` with a native exception type produces an ordinary C++ `throw`; it is visible both from TrustLang and from external C++ code:

```trust

\\std();
\\stdcpp\stdexcept();

fail(n: Int32): Int32 := {
    if (n < 0) { throw std::runtime_error("negative"); };
    return n;
};
```

The generated C++ contains `throw std::runtime_error("negative")`, so an external C++
`catch (const std::exception& e)` catches it in the original type.

## The `finally` block {#finally}

After `try`/`catch`/`else` a `finally` block can be given, which runs on **any** exit from the
try construct — normal, by `return`, by `throw` or by a named jump. In the base syntax the
marker is `-->` **after** the block; the DSL form is `finally { ... }`:

```trust
try { A } catch(e:std::runtime_error) { B } finally { C };
try { A } finally { C };
```

In the body of `finally` `return`/`throw`/`break`/`continue` are forbidden: an RAII guard cannot correctly perform
an outer jump, and an exception from a destructor during an active exception leads to `std::terminate`.

## Runtime errors, `@assert`/`@verify` and `throw` {#safety}

Runtime safety checks throw standard C++ exceptions:
- signed integer overflow — `std::overflow_error`; division/remainder by zero — `std::domain_error`;
- failed dynamic/exact cast — `std::bad_cast`;
- container bounds (`v[i]`/`insert`/`erase`, `at`) — `std::out_of_range`;
- `nullptr`, an expired `weak`/an empty `shared`, `to_unique` with several owners — `std::runtime_error`;
- narrowing out of range (`:Char(v)`) — `std::range_error`;
- `std::optional::value()` on an empty value — `std::bad_optional_access`, `std::expected::value()` on an error —
  `std::bad_expected_access<E>` (under the C++11 fallback — `trust::BadOptionalAccess`/`trust::BadExpectedAccess<E>`).
- `std::format` and dynamic format string errors — `std::format_error` (printf style — `std::runtime_error`).
All of them are caught by `catch(:std::exception)` / `catch(_)` (and a matching branch by type).

```trust
\\std();
\\stdcpp\stdexcept();

@main(): Int32 := {
    v: Int32 := 200;
    try {
        c: Char := :Char(v);       # narrowing out of range -> std::range_error
        @print("unexpected {}\n", :Int32(c));
    } catch(e: std::range_error) {
        @print("caught: {}\n", e.what());
    };
    return 0;
};
```
