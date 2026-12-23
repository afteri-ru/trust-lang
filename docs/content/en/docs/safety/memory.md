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
- Since interaction with C++ code is required, it is impossible to completely abandon raw pointers to data, but strict restrictions are introduced for them at the level of the compiler (static compiler) in order to [limit errors when working with memory](https://github.com/rsashka/memsafe).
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

**Reference kinds (`RefType`; a value type has no reference kind — it is not an enumerator value):**

| Kind (`@[reftype("…")@]`) | Marker | Meaning | C++ type | Copyability |
|---|---|---|---|---|
| `shared` | `&*` | shared ownership (reference counter) | `std::shared_ptr<T>` | copied (the counter grows) |
| `weak` | `&?` | weak (non-owning) reference to `shared` | `std::weak_ptr<T>` | copied |
| `unique` | `&!` | exclusive ownership (single owner) | `std::unique_ptr<T>` / `std::unique_ptr<T, D>` (with a deleter) | **move-only** |
| `ptr` | `@[reftype("ptr")@]` | raw pointer (explicit only) | `T*` | copied |
| `ref` | `@[reftype("ref")@]` | native reference (explicit only) | `T&` | — |
| `mptr` | `@[reftype("mptr")@] Class::Member` | pointer to member | `T C::*` | copied |
| `rref` | `@[reftype("rref")@]` | rvalue reference (native kind) | `T&&` | — (rebind) |

A dependent view is a **property** (`@[dependent@]`), not a reference kind; the `&` borrow creates a
plain `T&` reference. A double pointer `T**` is expressed by the `ptr<ptr<T>>` composition (a nested
reference type, e.g. via an alias); the `trust::Locker<T>` access guard is a library type returned by
`lock()`/`lock_const()` for `shared`/`weak` (not a reference kind).

Examples:

```python
s : @[reftype("shared")@] Int32 := 5;    # canonically: the kind is on the type -> std::shared_ptr<int32_t>
u : @[reftype("unique")@] Int32 := 10;    # std::unique_ptr<int32_t>
w : @[reftype("weak")@] Int32 := &? s;   # std::weak_ptr<int32_t> (weak is created explicitly with &?)
x : &*Int32 := 5;                        # marker on the TYPE: the same as shared
&* y := 7;                               # marker on the VARIABLE, type omitted (auto-inference) -> shared
&? z := &? x;                            # weak from shared (auto-inference)
&* bad : Int32 := 5;                     # ERROR: the kind is on the variable, but the explicit type has no kind
&* dup : &*Int32 := 5;                   # WARNING -Wref-kind-dup (redundant qualifier)
x : &*^Int32 := 5;                       # marker with '^': const binding -> const std::shared_ptr<int32_t>
x : @[reftype(ptr)@] Int32^ := ...;     # low-level const pointee -> const int32_t* (part of the type identity)
```

**Copyability and covariance.** `shared`/`weak` are copied; `unique` is **move-only** — copying
(initialization/assignment from another `unique`) is forbidden; ownership transfer is `a :=: b` (swap),
`a :=: _` (move-discard, also valid as an initializer expression) or `move(x)`/`@move(x)`.
`shared<Derived>` → `shared<Base>` and `weak<Derived>` → `weak<Base>` are covariant (including inside
`Optional<shared<...>>`); `shared` ↔ `weak` without `&?` and changing the policy/lock are forbidden.
Implicit `self` → owning `shared` is an error (the copy loses object identity; use `shared_from_this()`).

**Reference-kind operations.** Operation admissibility (dereference, copy to value, binding, write-through,
reset `= _`, address-of, member access, covariant upcast) is defined by a single `RefType × operation`
contract; conversion in a position (argument, initialization, assignment, return, field, element) is
checked by one rule owned by the type system.

**Native kinds.** Raw kinds (`ptr`/`ref`/`rref`) are specified only by an explicit `@[reftype(...)@]` (a transitional compatibility axis
with C++) and are not mixed with smart references. `T**` is the `ptr<ptr<T>>` composition.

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

The attribute `@[deleter(D)@]` specifies a deleter functor (`D::operator(V*)`) for **owning** kinds:

```python
h : @[reftype("unique")@] @[deleter(FileDeleter)@] File := open_file(...);
```

- It is allowed only on owning kinds (`unique`/`shared`); on non-owning kinds it is an error.
- For `unique`, `D` is **part of the type**: `std::unique_ptr<T, D>`, therefore
  `unique<T, D1>` and `unique<T, D2>` are different types.
- For `shared`, `D` is **erased** from the type (`std::shared_ptr<T>`; the deleter is erased) and is applied at creation/`adopt`.

## Lifetime regions and `@[lifetime@]` {#region}

`@[lifetime(<area>[, <name>])@]` marks a **non-owning view** (`ptr`/`ref`/`rref`) with a validity boundary (a region). The contract is validated; static region analysis and escape rules for returning from a function are under development. Details — in [Status](../status/).

## Address stability (`@[pin@]`) {#pin}

`@[pin@]` (the address is part of the object identity) — an analysis-only contract: assignment/move/swap
of a pinned object is forbidden; it is not part of the C++ type or name mangling.

## Dereferencing and capture {#lock}

Access depends on the reference KIND:

- **native `ref`** (`@[reftype("ref")@]`, C++ `T&`) addresses the object DIRECTLY: `r.field`, `r.method()`,
  `r + 1`, `r == 0` — WITHOUT `*`; dereferencing `*r` on `ref` is an **error**; passing `ref<T>` to a
  value parameter `T` and `:T(r)` **copy the value** (including string families);
- **`ptr`/`shared`/`weak`/`unique`** — access via the dereference operator; `*` removes ONE level
  of reference: for `shared` — capture (with locking during synchronization) and access to the data; for
  `weak` — UPGRADE to an owning `shared` (the same object; the data is obtained with a second `*`: `**w`):

- `*ref` — capture for reading/writing (for `weak`: upgrade to an owning `shared`);
- `**weak` — the value through weak (upgrade + dereference);
- `*^ref` — capture for reading only (const);
- `&^ref` — create a **const** reference (`const T&`) from a non-const variable; the target is read-only,
  writing through it is a compile error. Taking a non-const reference (`&ref`) from an immutable value is
  an error (use `&^ref`);
- `with(l = *ref) { ... }` — holding the capture for the whole block (for `ptr`/`shared`/`weak`/`unique`);
  several references — a group capture. `with(x = ref)` without `*` copies the reference instead of capturing
  it (warning `-Wwith-without-capture`); a native `ref` needs no `with` — access the object directly.

A repeated capture of the same object in one expression (`*a + *a`) is a warning `-Wdouble-capture`
(for synchronized references this is self-locking).

**Handle API of references (`shared`/`weak`):** methods of the wrapper itself (without dereferencing) —
`has_value()` (single presence/liveness check) and `reset()` (reset to an empty valid state). Access to
pointee members requires an explicit `*`. `*w` on an expired weak returns an empty `shared`;
dereferencing an empty reference (`**w`/`(*p).field`) throws `trust::Error`
(caught by `catch(e:Error)`, `catch(:std::runtime_error)`, `catch(:Exception)`, `catch(_)`). Chaining after
a dereference is supported: `(*r).field.method`, `(*r).field[i]`.

**Reset `= _`:** `Optional<T>` → `std::nullopt`; `weak`/`shared`/`unique` → `reset()` (an empty valid
reference); `dependent` view → release the view; value types → back to the uninitialized state (reading
before a new write is an error). Declaring `x : shared<T> := _` (likewise `weak`/`unique`/`Optional<T>`)
creates an empty valid reference. A write to a projection (`(*p).weak_field = _`, `p.field = _`) does not
change the initialization state of the root `p`.

Guarded access to a synchronized object is provided by the guard `trust::Locker<T>` (for `shared`/`weak`;
the result of `lock()`/`lock_const()`). `unique` has no access policy: there is only one owner,
therefore access `*u` is direct, without a runtime guard. Raw `ptr` pointers (including the nested `ptr<ptr<T>>`)
are dereferenced through
`trust::checked_deref` — a `nullptr` check that throws instead of UB; the native `ref` is used directly
(C++ reference semantics), without dereference.

**Creating owning references (in-place).** `&* x := :T(args)` and `&* x := T(args)` with a declared
constructor build the object **directly in the control block** (`ref_from_emplace`/`ref_from_emplace_as`),
with no temporary object and no hidden copy (important for AST nodes or types with a user-defined
destructor); `&* x := value` copies/moves a ready value (`ref_from_value`).

**Self-reference (`shared_from_this()`/`weak_from_this()`).** A class marked
`@[enable_shared_from_this@]` derives from `std::enable_shared_from_this<C>`; its methods can call
`shared_from_this(): shared<C>` and `weak_from_this(): weak<C>` (the control block is attached when the
object is created through `shared`; for synchronized `AccessShared` the control block is not attached —
`shared_from_this()` throws `trust::Error`; a call outside a marked class method is a compile error). In
a `@[const@]` method the result is `shared<const C>`/`weak<const C>` (mirroring the C++ const overloads
of `std::enable_shared_from_this`): declare the return type with pointee-const
(`@[reftype("shared")@] C^`) or remove `@[const@]` from the method; returning it as `shared<C>` is a
semantic error (dropping pointee-const is forbidden).

```trust
@[enable_shared_from_this@]
Node ::= :Class {
    self_ref(): @[reftype("shared")@] Node := { return shared_from_this(); };
};
```

**Migrating intrusive `SharedImpl`/`SharedObj`:** `SharedObj`/`SharedImpl<T>` → `shared<T>`;
`pickup(raw*)`/`SASS_MEMORY_NEW(T, args...)` → `&* x := :T(args)`; `detach()` is **not** emulated
with a raw pointer (dangling/UB risk — return a covariant `shared<Base>` or use an explicit C++ adapter
at the boundary); `shared_from_this()` → `@[enable_shared_from_this@]` or a `weak` self field + `*w`.
Back/cyclic edges — `weak` or indices.

## Move and exchange of ownership {#move}

The operator `:=:`:

- `a :=: b` — exchange of the variables (ownerships/references) themselves of the same kind; the types must
  be compatible (exchange is also possible for values);
- `*a :=: *b` — exchange of values through the references;
- `x :=: _` — move to discard (the owner remains moved-from; for `unique`/`shared` the resource is
  released automatically);
- `move(x)` → `x :=: _`, `swap(a, b)` → `a :=: b` (`@move`/`@swap` are the same macros).

Ready-to-run examples — in the [playground](/en/playground/?file=refs) and [playground](/en/playground/?file=shared_ref_interop).
