---
title: View invalidation control
tags: [safety, references, dependent]
description: Preventing source mutation while derived views are alive
weight: 70
---

A view (an iterator, span, borrowed reference) becomes invalid when its source data changes.
TrustLang tracks such derived values and reports a source mutation while the view is still in use —
at compile time, not at run time.

> This is not Rust's borrow model: the checker verifies **view invalidation on source mutation or
> move**, not exclusivity of borrows.

## What is tracked

- **Views:** iterators (`chars()` and others), `StrSpan`/`ByteSpan`/`StrCursor`, the result of a
  `@[dependent@]` method, a borrow `& value`, a `&?` watcher (`weak`) from `shared`, and a lambda
  capturing by reference.
- **Dependent types and members:** a class/type marked `@[dependent@]`; a method or function
  returning a view into internal data; a variable marked `@[dependent@]`.
- **Containers of views:** `Vector<StrSpan>`, `Array<StrSpan, N>`, `Optional<StrSpan>` — while such
  a container is alive, its source cannot be mutated; returning it from a local source is an error.

## Example

```trust
s : StrChar := "abcdef";
xs : Vector<StrSpan> := [strSpanOf(s),];
s = "changed";        # error: source mutated while xs is alive
```

```trust
v : Int32 := 5;
r : &Int32 := & v;   # borrow depends on v
v = 7;               # error: source mutated while the view is alive
```

```trust
&* x := 5;
&? w := &? x;         # weak watcher
x :=: _;              # warning: source moved while the watcher is alive
```

The dependency is released by assigning an independent value (`w = b;`), resetting (`w = _;`), leaving
scope, or calling a `@[releases@]` method (`clear()`/`reset()`). A view created **after** the
mutation is valid.

## What is not a violation

- A value copy (`obj[i]`, copying an object) is not a view.
- `weak` expiration is a regular runtime check (`has_value()`; dereferencing throws `Error`).
- Returning a `ref`/`ptr` from a function and passing views between functions are diagnosed
  conservatively.
- Const methods are not mutations; moving `shared` while a `weak` watcher is alive is safe (warning).

See [Memory management](memory/) for the attribute details and the
[playground](/en/playground/?file=refs_dependent) for a runnable example.
