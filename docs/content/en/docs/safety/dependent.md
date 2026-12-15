---
title: Derived view invalidation control
tags: [safety, references, dependent]
description: >
    Tracking of derived views (iterators/observers) and prohibition of source mutation while
    they are alive
weight: 70
# draft: true
---

Invalidation control protects against **dangling/stale views**: a view (pointer, iterator) obtained
from an object's data becomes invalid when that data changes. *TrustLang* tracks such dependent
variables and reports **mutation of the source while dependents are alive** — at compile time,
not at runtime.

> **Important: this is not the Rust borrowing model.** TrustLang has no "borrow" as a language
> entity: there are no exclusive/shared loans, two-phase borrows, loan liveness, or the
> "aliasing XOR mutability" rule. `dependent` is the name of the mechanism; what is checked
> is the **invalidation of a derived view when the source is mutated/moved**. The full
> specification is `include/semantic/ref/DEPENDENT_CHECKER.md` in the sources.

## Model

- **Source** (owner) — the object whose data the view was obtained from.
- **Derived view** (dependent) — a variable addressing the source's data: a view object
  (iterator/span), the result of a `@[dependent@]` method, a native reference/pointer, a `& value`
  borrow (`dependent`, C++ `T&`), or a `&?` observer (`weak`) obtained from `shared`.
- **Invalidation**: mutating/moving/resetting the source makes a previously obtained view invalid.
  Therefore the diagnostic is reported **at the mutation point**, not on later use.
- **Release**: `dep = _;`, rebinding (`dep = other;`), or the view leaving its scope.
- **Ordering**: a view created **after** a mutation is valid; only views created before it are
  invalidated.
- **Flow-sensitive analysis**: view liveness is computed over the CFG (branches, loops,
  `break`/`continue`/`return`/`throw`); for `&?` observers the last use is taken into account.
  Same-named variables in different scopes are never conflated.
- **Escape**: returning a `@[dependent@]` view or storing it into a non-view place is reported as
  `dependent-escape` (**Error by default**); a `&?` observer is refcount-safe. Returning a `dependent`
  value derived from a local source (including `*n` — dereferencing a local owner) is also an escape;
  returning a native reference/pointer (`ref`/`ptr`) from a function definition is forbidden (NR1).
  `-q` suppresses only warnings, never errors; an explicit `-Wdependent=ignore` /
  `-Wdependent-escape=ignore` is a deliberate opt-out from the guarantee.

## Three distinct mechanisms

| Mechanism | What it controls | Diagnostic |
|---|---|---|
| The `@[dependent@]` attribute | the contract "this object holds a view into someone else's data"; set on a class/type, method, or variable | `-Wdependent` (**Error** by default), `-Wdependent-escape` (**Error** by default); `=ignore\|warning\|error` |
| Smart-reference views (`&?`) | a `&?` observer from `shared`: source mutation/move while the observer is alive (weak expiry is safe — Warning by default) | `-Wdependent-owner-mutated`, `-Wdependent-owner-moved`, `-Wdependent-region-mismatch`, `-Wdependent-escape` |
| `Shared::borrow()` | a **runtime** observer (`SharedBorrowedRef`): expiry is checked at runtime (`valid()`/`access()`) | — (not a static analysis) |

## What the `@[dependent@]` attribute tracks

- a **class/type** marked with `@[dependent@]` (by contract it holds a view/pointer to someone else's
  data — any variable of such a type is dependent). The attribute is **inherited by derived types**
  (specializations/kinds, e.g. the iterator kinds `IterForward<T>`/`IterBidirectional<T>` and view
  types `StrSpan`/`ByteSpan`/`StrCursor`); no separate marking of methods is required;
- a **method** and a **free function** marked with `@[dependent@]` (they return a view into internal
  data / the passed argument — the result depends on the object/argument: `strSpanOf`, `byteSpanOf`,
  `cursorOf`, `data`/`c_str`/`chars`);
- a **variable** marked with `@[dependent@]` (it explicitly declares the variable dependent).

Tracking is **by the declared `@[dependent@]` contract** (type/method/function/variable), NOT by
expression form: value-copies (including `obj[i]` — a **copy** of an element) are not dependent. For
smart references (`shared`/`weak`) their views are tracked by a separate analyzer (`-Wdependent-*`);
`unique` is monopolistic ownership and has no views/aliases.

## What is NOT a violation

- Mutating/moving/resetting a `shared` source while a `weak` observer is alive is normal refcount
  behavior (the observer expires safely; accessing it throws `trust::Error`);
  `-Wdependent-owner-mutated` does not fire for `shared`, `-Wdependent-owner-moved` is a Warning by
  default;
- a value-copy (`obj[i]`, copying an object) is not a view;
- expiry of `weak`/`SharedBorrowedRef` is a runtime check (`valid()`/`access()`), not static
  invalidation.

## Examples

The `@[dependent@]` contract can be attached to a variable (explicit dependency), to a class/type
(all variables of the type are dependent), or to a method (its result is dependent on the object).
A by-value borrow (`& value`) makes the view dependent automatically:

```trust
v : Int32 := 5;
r : &Int32 := & v;          # r is a dependent borrow of v (C++ `int32_t& r = v;`)
v = 7;                      # ERROR -Wdependent: source mutation with a live view
```

```trust
a := [1, 2, 3,];
@[dependent@] w := a;        # w is dependent on a
a = [4, 5, 6,];             # ERROR -Wdependent: source mutation with a live view
```

Removing the dependency — by reassigning with an independent value:

```trust
a := [1, 2, 3,];
b := [9, 9, 9,];
@[dependent@] w := a;
w = b;                      # dependency removed
a = [4, 5, 6,];             # OK
```

A view from `shared` (`&?` — a weak observer); moving/resetting the source while the observer is
alive is a Warning `-Wdependent-owner-moved` (the observer expires safely; use `=error` for a strict
error):

```trust
&* x := 5;
&? w := &? x;
x :=: _;                    # WARNING: source moved while a weak observer is alive
```

An interactive borrow example — [playground refs_dependent](/en/playground/?file=refs_dependent).

## Regions and lifetimes

The view's lifetime must not exceed the source's lifetime (`dependent-region-mismatch`). The region is
inferred from the storage: local/temporary — `scope`, `@[thread_local@]` — `thread`,
static/global — `program`. For a refcount observer, exceeding the source's region is not UB
(expiry is safe) — it is a contract check; native references are governed by NR1–NR4 (`NativeRefHook`).

A lambda reference capture is also a view: while the lambda value is alive, the captured local source
must not be mutated/moved, and returning it / passing it by value / storing it into a field is an
escape:

```trust
z := 1;
g := [&z](d:Int32):Void { z = z + d; };   # g is a view of z
z = 10;                                  # ERROR -Wdependent: source mutation
```

> **Status.** The `&?` operator creates a `weak` observer from `shared`, while `&` creates a dependent
> borrow (`dependent`, C++ `T&`) of an lvalue of any kind (including a `shared` handle, NOT weak). For the
> exclusive `unique` a borrow is FORBIDDEN (`& u` → error; only move/swap are allowed). The analysis is
> flow-sensitive (CFG, branches/loops/early exits); interprocedural effects are not modelled (parameters are passed by value).

Tests: `test/lit/pipeline/diag/dependent/value_copy_not_tracked.src` (a value-copy is not tracked);
invalidation diagnostics — `test/lit/pipeline/diag/dependent-flow/*`.
