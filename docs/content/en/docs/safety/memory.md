---
title: Memory management and shared access
tags: [syntax, memory-safety, concurrency]
weight: 40
---


No single memory management approach is the best or universal: different approaches win under different conditions:

- Manual memory management can do anything, except one thing — guarantee the absence of errors.
- Ownership and derived-view invalidation analysis at compile time makes it possible to prove the correctness of code without additional
runtime checks, but some scenarios and algorithms cannot be proven statically at compile time.
- Counting strong and weak references at runtime is convenient for shared ownership, but has a non-zero
cost and does not protect against cyclic and cross dependencies.
- Garbage collection simplifies working with complex cyclic structures, but has the most expensive overhead
and non-deterministic execution.
- None of the listed memory management approaches includes the issues of inter-thread
memory access synchronization.

Therefore, choosing only one memory management approach in a programming language means deliberately limiting its capabilities and adding unnecessary overhead. For these reasons, the memory management concept of *TrustLang* allows extending the implementation of the memory management model with minimal impact on the language syntax and is defined by the requirements (guarantees) for working with memory.

## Memory management model {#concept}

- The language semantics divides variables not by the method of internal implementation, but by semantics, i.e. a variable by value may store data in the heap, but when copying, a copy of all its data located in the heap must also be created.
- A complete description of an object's lifetime always includes several **orthogonal** axes and no abbreviated symbolic notation can in principle encode the whole set of combinations (reference kind, access, region membership (lifetime), presence of a destructor for the object, etc.). Therefore, the abbreviated symbolic notation of variable types is intended only for variables whose lifetime the compiler can verify automatically at compile time (mainly for **local scopes**).
- The identity of data types includes not only reference types, but also the methods of inter-thread access synchronization.
- Since interaction with C++ code is required, it is impossible to completely abandon raw pointers to data, but strict restrictions are introduced for them at the level of the compiler (static analyzer) in order to [limit errors when working with memory](https://github.com/rsashka/memsafe).
- Working with memory must also include [protection of the stack from overflow](/en/docs/safety/stack_check/).

The memory management model is described below; the current implementation boundaries are listed in [Status](/en/docs/status/).
These and other project concepts can be discussed on Reddit https://www.reddit.com/r/trust_lang/

## Lifetime model: orthogonal axes {#rules}

The lifetime of an object is described by several **orthogonal** aspects; each is expressed by its own attribute (one attribute — one aspect).

| Aspect | Attribute | Meaning | Part of the type identity |
|---|---|---|---|
| Ownership (reference kind) | `@[reftype(<kind>)@]` | who owns the object and how | yes |
| Access/synchronization | 2nd/3rd argument of `reftype` | how access is synchronized | yes |
| Object dependency  | `@[dependent@]` | an object's data depends on another source (invalidated when it is mutated) | no (analysis only) |
| Lifetime region | `@[lifetime(<area>[, <name>])@]` | how long a non-owning view is valid | no (analysis only) |
| Destruction | `@[deleter(D)@]` | how the resource is released | yes for `unique`, erased for `shared` |
| Mutability | `@[const@]` / `^` | constness of access | qualifier |
| Address stability | `@[pin@]` | the address is part of the identity (no assign/move/swap) | no (analysis only) |

The reference kind is specified by the attribute `@[reftype("...")@]` (or the symbolic marker `&!`/`&*`/`&?`/`&`) before the **type** (i.e. after `:`)
or before the **variable** only when the type is omitted (inferred from the initializer).
Nested references are expressed by a chain of separate reference types, not by a "reference to a reference" in one declaration.

## Reference kinds {#variables}

All variants of the reference kind (`RefType`):

| Kind (`@[reftype("…")@]`) | Marker | Meaning | C++ type | Copyability |
|---|---|---|---|---|
| `value` | — | ownership of a value (no reference) | `T` | by the type `T` |
| `shared` | `&*` | shared ownership (reference counter) | `trust::Shared<T>` | copied (the counter grows) |
| `weak` | `&?` | weak (non-owning) reference to `shared` | `trust::Weak<trust::Shared<T>>` | copied |
| `dependent` | `&` | dependent reference (C++ `T&` analog): local, non-escaping, tied to its owner | `T&` | — (rebind) |
| `unique` | `&!` | exclusive ownership (single owner) | `trust::StaticUnique<T>` (inline) / `trust::Unique<T,D>` (with a deleter) | **move-only** |
| `ptr` | `@[reftype("ptr")@]` | raw pointer (explicit only) | `T*` | copied |
| `ref` | `@[reftype("ref")@]` | native reference (explicit only) | `T&` | — |
| `mptr` | `@[reftype("mptr")@] Class::Member` | pointer to member | `T C::*` | copied |
| `rref` | `@[reftype("rref")@]` | rvalue reference (native kind) | `T&&` | — (rebind) |
| `ptrptr` | `@[reftype("ptrptr")@]` | pointer to pointer | `T**` | copied |
| `locker` | — (only a result of `lock()`, not declarable) | access guard to `shared`/`weak` | `trust::Locker<T>` | move-only |

Examples:

```python
s : @[reftype("shared")@] Int32 := 5;    # canonically: the kind is on the type -> trust::Shared<int32_t>
u : @[reftype("unique")@] Int32 := 10;    # trust::StaticUnique<int32_t> (inline, zero-cost)
w : @[reftype("weak")@] Int32 := s;      # trust::Weak<trust::Shared<int32_t>>
x : &*Int32 := 5;                        # marker on the TYPE: the same as shared
&* y := 7;                               # marker on the VARIABLE, type omitted (auto-inference) -> shared
&? z := & x;                             # weak from shared (auto-inference)
&* bad : Int32 := 5;                     # ERROR: the kind is on the variable, but the explicit type has no kind
&* dup : &*Int32 := 5;                   # WARNING -Wref-kind-dup (redundant qualifier)
x : &*^Int32 := 5;                       # marker with '^': const binding -> const trust::Shared<int32_t>
x : @[reftype(ptr)@] Int32^ := ...;     # low-level const pointee -> const int32_t* (part of the type identity)
```

**Copyability.** `shared`/`weak` are copied; `unique` is **move-only** — copying (initialization/
assignment from another `unique`) is forbidden, ownership transfer is only `a :=: b` (swap) or `a :=: _`.

**Native kinds.** Raw kinds (`ptr`/`ref`/`rref`/`ptrptr`) are specified only by an explicit `@[reftype(...)@]` (a transitional compatibility axis
with C++) and are not mixed with smart references.

## Access policies (the access and synchronization axis) {#access}

A policy is the 2nd (and, if necessary, the 3rd — the implementation class) argument of `reftype`; it is part of the type.
Custom access policies are specified only for `shared`/`weak`. `unique` has **no access policy**:
monopolistic (exclusive) access of the single owner is a property of the kind itself, not a parameter.

```python
s : @[reftype("shared", AccessMutex)@] Int32 := 5;    # trust::AccessShared<int32_t, AccessMutex>
```

| Kind | Policies | Access form |
|---|---|---|
| `shared`/`weak` | `AccessMutex`, `AccessRwMutex`, `AccessSingleThread` | guarded capture `lock()`/`lock_const()` |
| `unique` | none (monopolistic access is a property of the kind) | direct access `*u` (zero-cost) |

## Deleter: releasing external resources {#deleter}

The attribute `@[deleter(D)@]` specifies a deleter functor (`D::operator()(V*)`) for **owning** kinds:

```python
h : @[reftype("unique")@] @[deleter(FileDeleter)@] File := open_file(...);
```

- It is allowed only on owning kinds (`unique`/`shared`); on non-owning kinds it is an error.
- For `unique`, `D` is **part of the type**: `trust::Unique<T, D>` (like `std::unique_ptr<T, D>`), therefore
  `unique<T, D1>` and `unique<T, D2>` are different types.
- For `shared`, `D` is **erased** from the type (`trust::Shared<T>`) and is applied at creation/`adopt`.

## Lifetime regions and `@[lifetime@]` {#region}

`@[lifetime(<area>[, <name>])@]` marks a **non-owning view** (`ptr`/`ref`/`rref`/`ptrptr`) with a validity boundary (a region). The contract is validated; static region analysis and escape rules for returning from a function are under development. Details — in [Status](../status/).

## Address stability (`@[pin@]`) {#pin}

`@[pin@]` (the address is part of the object identity) — an analysis-only contract: assignment/move/swap
of a pinned object is forbidden; it is not part of the C++ type or name mangling.

## Dereferencing and capture {#lock}

Access to the value of a reference is the dereference operator. `*` removes ONE level of reference:
for `shared` — capture (with locking during synchronization) and access to the data; for `weak` — UPGRADE
to an owning `shared` (the same object; the data is obtained with a second `*`: `**w`):

- `*ref` — capture for reading/writing (for `weak`: upgrade to an owning `shared`);
- `**weak` — the value through weak (upgrade + dereference);
- `*^ref` — capture for reading only (const);
- `&^ref` — create a **const** reference (`const T&`) from a non-const variable; the target is read-only,
  writing through it is a compile error. Taking a non-const reference (`&ref`) from an immutable value is
  an error (use `&^ref`);
- `with(l = *ref) { ... }` — holding the capture for the whole block; several references — a group capture.

A repeated capture of the same object in one expression (`*a + *a`) is a warning `-Wdouble-capture`
(for synchronized references this is self-locking).

Guarded access to a synchronized object is provided by the guard `trust::Locker<T>` (for `shared`/`weak`;
the result of `lock()`/`lock_const()`). `unique` has no access policy: there is only one owner,
therefore access `*u` is direct, without a runtime guard. Raw `ptr`/`ptrptr` are dereferenced through
`trust::checked_deref` — a `nullptr` check that throws instead of UB; the native `ref` is dereferenced
directly (C++ reference semantics).

## Move and exchange of ownership {#move}

The operator `:=:`:

- `a :=: b` — exchange of the variables (ownerships/references) themselves of the same kind; the types must
  be compatible (exchange is also possible for values);
- `*a :=: *b` — exchange of values through the references;
- `x :=: _` — move to discard (the owner remains moved-from; for `unique`/`shared` the resource is
  released automatically);
- `@move(x)` → `x :=: _`, `@swap(a, b)` → `a :=: b`.


