---
title: Context manager (with)
tags: [operators, context, raii, references]
description: >
    Group capture of references and automatic resource release (RAII)
weight: 40
---

The single reference-capture and access-synchronisation operator (`*ref`, `*ref(...)`)
acts for one operation. Capturing a reference/synchronisation object is a relatively slow
operation, so doing it for every operation is inefficient. The **context manager** (`with`)
captures several references/objects at once and runs a group of operations under a shared lock,
and also serves **automatic resource release (RAII)** when leaving the block.

In the base syntax it is the operator `|&| ( ... )` (group reference capture); in DSL it corresponds to the `with` macro
(see [Keyword syntax (DSL)](../syntax/macros/)). Comparison of the notations on the example of
capturing-and-locking a reference:

<table>
<tr><th>DSL macros</th><th>Base syntax</th></tr>
<tr><td><pre><code>with(lock = *ref) {
    ...   # critical section
};</code></pre></td><td><pre><code>|&| ( lock = *ref ) {
    ...   # critical section
};
</code></pre></td></tr>
</table>

## Reference capture and locking {#lock}

Reference variables are declared by the attributes `@[reftype("shared")@]`/`@[reftype("weak")@]` and
translated to `std::shared_ptr`/`std::weak_ptr` (guarded ones — `trust::AccessShared`/`trust::Weak<AccessShared>`); the take operator `*ref`/`*^ref` captures the reference
(`trust::lock`/`trust::lock_const`) and returns the guarded access `trust::Locker<T>`. More on reference
types and the reference model — in [Memory management](../safety/memory/).

`with` keeps a list of `(lock, binding)` pairs and binds the captured references to names inside the body:

```trust
with(lock = *ref) {     # capture-and-lock the reference ref
    ...     # critical section
} else { 
    ...     # capture failure (ref == nullptr) → else
};         
```

- `with(lock = *ref)` — creates a temporary lock `auto __cap = ref.lock();`, the binding `lock()`
  is dereferenced automatically into the value; calling `lock()` throws `Error` on failure → the `else` branch.
- `with(_ = *ref)` — capture the reference for the whole body without binding the value.
- `with(*ref)` — a temporary lock: released immediately, the body runs without the lock.
- `with(s = *w)` for weak (`*w` — upgrade into an owning `shared`): the binding `s` is an owning `shared` reference
  held for the duration of the block.
- Binding a reference variable without `*`/`*^` (`with(v = ref)`) — a compiler warning.

## Automatic resource release (RAII) {#raii}

Besides capturing references, the context manager can allocate and release resources: when leaving the
block the [object destructor](../types/class/) is called (for objects by value). Release
happens before entering the `else` branch, if any:

```trust
with(name = expr, ...) {  # RAII capture of values
    ...
} else { 
    ...     # if an exception occurs in the initializer expr
};           
```

This guarantees closing files, releasing captured resources, etc. regardless of how
the nested code finished (normally, by an exit or by an error).

## Cleanup after the body and `else` (`finally`) {#finally}

The context manager accepts a `finally` branch (the base form is `--> { ... }`), which
runs **after the body** and **after the `else` branch**, before releasing the lock and the capture destructors:

```trust
with(lock = *ref) {
    ...         # critical section
} else { 
    ...         # capture failure
} finally { 
    ...         # cleanup runs on any outcome of the body/else
};      
```

- Success: body → `finally` → capture destructors.
- Capture failure: `else` → `finally` (the bindings are already destroyed).
- An exception in the body: `finally` runs while the exception is in flight, then the exception is propagated out.
- The `finally` branch has its own scope and **does not see the `with` bindings** (it also runs on the
  capture-failure path, where the bindings no longer exist).
