---
title: Optional values (`std::optional<T>`)
weight: 12
tags: [types, optional]
---

`std::optional<T>` is a value that may be absent. In C++ it maps to
`std::optional<T>` (the `<optional>` header). The canonical type name is `std::optional<T>` (available after
an explicit import of `\\stdcpp\optional();`); `Optional`/`TOptional`/`optional` are second names of the same `TypeId`. Under C++17+ the type is the canonical
`std::optional<T>` (full C++ ABI). Under C++11/14 `std::optional` does not exist in C++: the same `TypeId`
binds to the trust implementation `trust::Optional<T>` (companion `@stdlib/builtin/optional.hpp`), the empty
value is `trust::nullopt`, and the empty `value()` error is `trust::BadOptionalAccess` (derives `std::exception`).

## Declaration syntax {#declaration}

The `?` marker is placed **after the name**, before `:`/`:=`:

```trust
x? : Int32 := 5;          # std::optional<int32_t> x = 5;
x? : Int32 := _;          # empty optional
x? := 5;                  # the type is inferred from the initializer, then wrapped
field? : Int32 := _;      # optional field
f(a? : Int32): Int32;     # parameter of type std::optional<int32_t>
```

The equivalent explicit notation is the public attribute `@[optional@]` (like `@[const@]` for `^`):

```trust
@[optional@] x : Int32 := 5;      # same as `x? : Int32 := 5`
f(@[optional@] a : Int32): Int32; # parameter `a? : Int32`
```

The `optional` attribute (and the `?` marker) is allowed only on a variable/field declaration or a function
parameter. In other positions (call argument, dictionary/enum/variant element, destructuring target,
type, function/class) it is an explicit error.

### Deferred inference {#deferred-inference}

`x? := _;` — a local optional variable with deferred inference of the inner type:

```trust
x? := _;
x = 5;                    # the inner type is inferred as the type of 5; the result is std::optional<T>
```

If the type is never inferred — the error "cannot infer type" when leaving the scope. At module
level `x? := _;` requires an explicit type, like `x := _;`.

`x? := someOptional;` is an error: it is ambiguous whether `std::optional<U>` or
`std::optional<std::optional<U>>` is meant. Use an explicit type or `x := someOptional;`.

## Explicit type `std::optional<T>` {#explicit-type}

In type positions (return, alias, cast, nesting) an explicit constructor is used:

```trust
g : std::optional<Int32> := 5;
n : std::optional<std::optional<Int32>> := _;   # nesting only explicitly
```

No `??`/`???`: the `?` sugar is exactly one level.

## Arity and compatibility {#arity}

- `std::optional<T>` has exactly one type argument; `std::optional<T, U>` is an error.
- `std::optional<T> ← value` is allowed if `value` is compatible with `T`.
- `T ← std::optional<T>` is forbidden: explicit access to the value is required.
- `std::optional<T> ← std::optional<U>` is allowed only when `T == U`.

## Accessing the value {#access}

The value is extracted **explicitly**; there is no implicit (flow) narrowing and no implicit logical use:

- `*opt` — checked unwrapping: empty (`_`) → an exception (fail-closed, not UB); equivalent to
  `opt.value()`. For reading from a const `std::optional<T>` the result is `const T&`.
- `opt.has_value()` — presence check (Bool); `opt.value()` — unwrapping (empty → exception);
  `opt.value_or(def)` — the value or the replacement `def`; `opt.reset()` — reset to empty; `opt.swap(other)` — swap.
  Variadic `emplace(Args...)` is not expressible with a single type parameter and is not declared.
- `if (opt)` (a bare `std::optional<T>` as a condition) is an **error**: presence is checked explicitly — `if (!!opt)`,
  `if (opt.has_value())` or `if (:Bool(opt))` (see [Conditions and loops](../operators/flow/)).

```trust
o : std::optional<Int32> := 5;
if (o.has_value()) {      # or if (!!o)
    v := *o;              # checked unwrapping (empty would be an exception)
    @print("{}\n", v);    # 5
};
```

## References and `_` {#references}

The reference kind is applied **before** the optional wrapper:

```trust
&* x? := 5;              # std::optional<shared<T>>
x? : &*Int32 := 5;       # the same, explicit
std::optional<&*Int32>        # short reference form in a type argument (without the attribute)
```

`x = _;` for an optional target means resetting to the empty value (`std::nullopt`).

```trust
x? : Int32 := 5;
x = _;                   # x = std::nullopt
```

`_` is a full-fledged none literal in contextual positions: its admissibility is determined by the target
type (initialization/assignment/`return`/call argument/literal element):

```trust
g : std::optional<Int32> := 5;
x : std::optional<Int32> := _;        # std::nullopt
f(a : std::optional<Int32>): Void;
f(_);                            # an empty optional as an argument
h(): std::optional<Int32> := { return _; };
xs : std::vector<std::optional<Int32>> := [1, _ ,];   # contextual wrapping of literal elements
```

For non-wrapper targets (for example `Int32`) `_` is a compilation error with a diagnostic about the target type.
The same rule applies to `shared`/`weak`/`unique` (`return _;` and the `_` argument give an empty
wrapper rather than `return;`/invalid C++).

## Expected result: `std::expected<T, E>` {#expected}

`std::expected<T, E>` is a value-or-error (module `\\stdcpp\expected();`). The canonical type is
C++23 `std::expected<T, E>` (full ABI); under C++11..20 it is the trust implementation `trust::Expected<T, E>`
(companion `@stdlib/builtin/expected.hpp`, the same member list). The error state is built through
`std::unexpected<E>` (access error — `std::bad_expected_access<E>`). Members: `has_value()`,
`value()`, `error()`, `value_or(def)`, `swap(other)`, dereference `*e`. Limitation: the
`std::expected<void, E>` specialization is not modelled.

## Difference from TypeScript {#typescript}

In TypeScript `x?: T` is `T | undefined`, and union types are flattened: there is no separate
`Option<Option<T>>`. In TrustLang the target type is `std::optional<T>`, which **does not
flatten**. Therefore nesting is expressed only by an explicit `std::optional<std::optional<T>>`, and
the arity of `std::optional<T>` is always 1.
