---
title: Memory management and shared access
tags: [syntax, memory-safety, concurrency]
weight: 40
---

No single memory management approach is the best or universal: different conditions favour different approaches:

- Manual memory management can do anything except one thing — guarantee the absence of errors.
- Analysis of ownership and invalidation of derived views at compile time allows proving code correctness without extra
runtime checks, but some scenarios and algorithms cannot be proven statically at compile time.
- Counting strong and weak references at run time is convenient for shared ownership, but has a non-zero
cost and does not protect against cyclic and cross dependencies.
- Garbage collection simplifies working with complex cyclic structures, but has the highest overhead
and non-deterministic execution.
- None of the listed memory management approaches includes inter-thread
synchronisation of memory access.

Therefore choosing only one memory management approach in a programming language means limiting its capabilities in advance and adding extra overhead. For these reasons the *TrustLang* memory management concept allows extending the memory model implementation with minimal impact on the language syntax and is defined by the requirements (guarantees) for working with memory.

## Memory management model {#concept}

- Language semantics divides variables not by internal implementation, but by semantics, i.e. a variable by value may hold data in the heap, but on copying a copy of all its heap data must be created as well.
- A complete description of an object lifecycle always includes several **orthogonal** axes, and no shorthand symbolic notation can encode the whole set of combinations (reference kind, access, region membership (lifetime), presence of a destructor, etc.). Therefore shorthand symbolic notation of variable types is intended only for variables whose lifecycle the compiler can verify automatically at compile time (primarily for **local scopes**).
- Data type identity includes not only reference kinds but also the ways of inter-thread access synchronisation.
- Since interaction with C++ code is required, *raw pointers* cannot be abandoned completely, but hard compiler-level (static analyser) restrictions are imposed on them to [limit memory errors](https://github.com/rsashka/memsafe).

You can discuss these and other project concepts on Reddit: https://www.reddit.com/r/trust_lang/

## Lifecycle model: orthogonal axes {#rules}

An object lifecycle is described by several **orthogonal** aspects; each is expressed by its own attribute (one attribute — one aspect).

| Aspect | Attribute | Meaning | Part of type identity |
|---|---|---|---|
| Ownership (reference kind) | `@[reftype(<kind>)@]` | who owns the object and how | yes |
| Access/synchronisation | 2nd `reftype` argument | how access is synchronised | yes |
| Object dependency | `@[dependent@]` | data behind the reference depends on another object (invalidated when it changes) | no (analysis only) |
| Scope/lifetime/region | `@[lifetime(<area>[, <name>])@]` | how long a non-owning view is valid | no (analysis only) |
| Destruction | `@[deleter(D)@]` | how the resource is freed | yes for `unique`, erased for `shared` |
| Mutability | `@[const@]` / `^` | constness of access | qualifier |
| Address stability | `@[pin@]` | the address is part of identity (no write/move/swap) | no (analysis only) |

The reference kind is set by the attribute `@[reftype("...")@]` (or the symbolic marker `&!`/`&*`/`&?`/`&`) before the **type** (i.e. right after `:`)
or before the **variable** name, if the type is inferred automatically (type inference from the initializer).

## Reference kinds {#variables}

| Kind (`@[reftype("…")@]`) | Marker | Meaning | C++ type | Copyable |
|---|---|---|---|---|
| `shared` | `&*` | shared ownership (reference count) | `std::shared_ptr<T>` | copyable (the count grows) |
| `weak` | `&?` | weak (non-owning) reference to `shared` | `std::weak_ptr<T>` | copyable |
| `unique` | `&!` | exclusive ownership (single owner) | `std::unique_ptr<T>` / `std::unique_ptr<T, D>` (with a deleter) | **move-only** |
| `ptr` | `@[reftype("ptr")@]` | raw pointer (local only) | `T*` | copyable |
| `ref` | `@[reftype("ref")@]` | native reference (local only) | `T&` | — |
| `mptr` | `@[reftype("mptr")@] Class::Member` | pointer to a class member | `T C::*` | copyable |
| `rref` | `@[reftype("rref")@]` | rvalue reference (native kind) | `T&&` | — (rebind) |

A dependent view is a **property** (`@[dependent@]`), not a separate reference kind.

Examples:

```trust
s : @[reftype("shared")@] Int32 := 5;    # canonical: kind on the type -> std::shared_ptr<int32_t>
u : @[reftype("unique")@] Int32 := 10;    # std::unique_ptr<int32_t>
w : @[reftype("weak")@] Int32 := &? s;   # std::weak_ptr<int32_t> (weak is created explicitly via &?)
x : &*Int32 := 5;                        # marker on the TYPE: same as shared
&* y := 7;                               # marker on the VARIABLE, type omitted (inferred) -> shared
&? z := &? x;                            # weak from shared (inferred)
&* bad : Int32 := 5;                     # ERROR: kind on the variable, but the explicit type has no kind
&* dup : &*Int32 := 5;                   # WARNING -Wref-kind-dup (redundant qualifier)
x : &*^Int32 := 5;                       # marker with '^': const binding -> const std::shared_ptr<int32_t>
x : @[reftype(ptr)@] Int32^ := ...;     # low-level const pointee -> const int32_t* (part of type identity)
```

**Native kinds.** Raw C++ reference kinds (`ptr`/`ref`/`rref`) are set only by an explicit `@[reftype(...)@]` attribute.
Shorthand notation exists only for smart references.

## Access policies (the access and synchronisation axis) {#access}

An access policy is the 2nd (and, if needed, 3rd — the implementation class) argument of `reftype`; it is part of the type.
User access policies are given only for `shared`/`weak`.

```trust
s : @[reftype("shared", AccessMutex)@] Int32 := 5;    # trust::AccessShared<int32_t, AccessMutex>
```

Access policies for shared variables determine how guarded access to the data is performed,
which runs simultaneously with the operation of capturing (dereferencing) the reference.

## Reference dereference and ownership capture {#lock}

Access to the value of a reference is the dereference operator. `*` removes ONE reference level:
for `shared` — capture (with locking when synchronised) and access to the data; for `weak` — conversion into an
owning `shared` (the data can be reached with a second `*`: `**w`):

- `*ref` — capture for read/write (for `weak`: upgrade into an owning `shared`);
- `**weak` — the value through a weak reference (upgrade + dereference);
- `*^ ref` — capture for reading only (const);
- `&^ ref` — create a **const** reference (`const T&`) from a non-const variable; the target is read-only,
  writing through it is a compilation error. Taking a non-const reference (`&ref`) from an immutable value is
  an error (use `&^ref`);
- `with(l = *ref) { ... }` — hold the capture for the whole block; several references — group capture.

- **group capture** of several references: `with(a = *r1, b = *r2) { a.field; b.method(); }` — for
  synchronised references (`ptr`/`shared`/`weak`/`unique`) the bindings are dereferenced in the body;
  `with(x = ref)` without `*` is a copy of the reference, not a capture (warning `-Wwith-without-capture`);
  for a native `ref` `with` is not needed — access is direct.

```trust
&* b := A();
x := (*b).x;          # dereference + field
y := (*b).f();        # dereference + method
with(p = *r1, q = *r2) {  # group capture of references
  p.value; q.value; 
};   
```

Re-capturing one object in one expression (`*a + *a`) is a warning `-Wdouble-capture`
(for synchronised references this is self-locking).

**Reset `= _`:** `std::optional<T>` → `std::nullopt`; `weak`/`shared`/`unique` → `reset()` (an empty
valid reference); a `dependent`-view → the view is released; value types — back to the
uninitialized state (reading before writing is an error). The declaration `x : shared<T> := _`
(similarly `weak`/`unique`/`std::optional<T>`) creates an empty valid reference. Writing to a projection
(`(*p).weak_field = _`, `p.field = _`) does not change the initialization state of the root `p`.

**Self-addressing (`shared_from_this()`/`weak_from_this()`).** A class with `@[enable_shared_from_this@]`
inherits `std::enable_shared_from_this<C>`; its methods can use `shared_from_this(): shared<C>` and
`weak_from_this(): weak<C>` (the control block is bound when the object is created via `shared`; for
synchronised `AccessShared` the control block is not bound — `shared_from_this()` throws
`std::bad_weak_ptr`; a call outside a marked class/method is a compilation error). In a `@[const@]` method
the result is `shared<const C>`/`weak<const C>` (like the C++ const overloads of `std::enable_shared_from_this`):
declare the return with pointee-const (`@[reftype("shared")@] C^`) or remove `@[const@]` from the method;
returning such a value as `shared<C>` is a semantic error (removing pointee-const is forbidden).

```trust
@[enable_shared_from_this@]
Node ::= :Class {
    self_ref(): @[reftype("shared")@] Node := { return shared_from_this(); };
};
```

## Move and ownership swap {#move}

The `:=:` operator:

- `a :=: b` — swaps the variables themselves (ownerships/references) of one kind; the types must be
  compatible (swapping is possible for values too);
- `*a :=: *b` — swaps the values behind the references;
- `x :=: _` — move into discard (the owner stays moved-from; for `unique`/`shared` the resource is
  released automatically);
- `move(x)` → `x :=: _`, `swap(a, b)` → `a :=: b` (`@move`/`@swap` — the same macros).

Ready examples — in the [playground](/en/playground/?file=refs).
