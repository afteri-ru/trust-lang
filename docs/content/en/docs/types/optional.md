---
title: Optional values (`Optional<T>`)
weight: 12
tags: [types, optional]
---

`Optional<T>` is a value that may be absent. It maps to C++ `std::optional<T>`
(the `<optional>` header).

## Declaration syntax

The `?` marker goes **after the name**, before `:`/`:=`:

```trust
x? : Int32 := 5;          # std::optional<int32_t> x = 5;
x? : Int32 := _;          # empty optional
x? := 5;                  # type inferred from the initializer, then wrapped
field? : Int32 := _;      # optional field
f(a? : Int32): Int32;     # parameter of type std::optional<int32_t>
```

The equivalent explicit spelling is the public `@[optional@]` attribute (like `@[const@]` for `^`):

```trust
@[optional@] x : Int32 := 5;      # same as `x? : Int32 := 5`
f(@[optional@] a : Int32): Int32; # parameter `a? : Int32`
```

The `optional` attribute (and the `?` marker) is allowed only on a variable/field declaration or a
function parameter. Any other position (call argument, dictionary/enum/variant element, destructuring
target, type, function/class) is an explicit error.

### Deferred inference

`x? := _;` is a local optional variable with deferred inner-type inference:

```trust
x? := _;
x = 5;                    # inner type inferred from the value; the result is Optional<T>
```

If no type is inferred, a "cannot infer type" error is reported at scope exit. At module
scope `x? := _;` requires an explicit type, just like `x := _;`.

`x? := someOptional;` is an error: it is ambiguous whether `Optional<U>` or
`Optional<Optional<U>>` is intended. Use an explicit type or `x := someOptional;`.

## Explicit `Optional<T>`

In type positions (return type, alias, cast, nesting) use the explicit constructor:

```trust
g : Optional<Int32> := 5;
n : Optional<Optional<Int32>> := _;   # nesting only explicitly
```

There is no `??`/`???` sugar: the `?` marker adds exactly one level.

## Arity and compatibility

- `Optional<T>` has exactly one type argument; `Optional<T, U>` is an error.
- `Optional<T> ← value` is allowed when `value` is compatible with `T`.
- `T ← Optional<T>` is forbidden: an explicit value access is required.
- `Optional<T> ← Optional<U>` is allowed only when `T == U`.

## Value access

The value is extracted **explicitly**; there is no implicit (flow) narrowing and no implicit logical use:

- `*opt` — a checked extraction: empty (`_`) → exception (fail-closed, not UB); equivalent to
  `opt.value()`. For reading from a constant `Optional` the result is `const T&`.
- `opt.has_value()` — presence test (Bool); `opt.value()` — extraction (empty → exception);
  `opt.value_or(def)` — the value or the replacement `def`.
- `if (opt)` (a bare `Optional` as a condition) is an **error**: presence is tested explicitly —
  `if (!!opt)`, `if (opt.has_value())` or `if (:Bool(opt))` (see [Conditions and loops](../operators/flow/)).

```trust
o : Optional<Int32> := 5;
if (o.has_value()) {      # or if (!!o)
    v := *o;              # checked extraction (empty would throw)
    @print("{}\n", v);    # 5
};
```

## References and `_`

The reference kind is applied **before** the optional wrapper:

```trust
&* x? := 5;              # Optional<shared<T>>
x? : &*Int32 := 5;       # the same, explicitly
Optional<&*Int32>        # the short form of the reference in a type argument (no attribute)
```

`x = _;` on an optional target resets it to the empty value (`std::nullopt`).

```trust
x? : Int32 := 5;
x = _;                   # x = std::nullopt
```

`_` is a full none-literal in contextual positions: whether it is valid is decided by the target
type (initialization/assignment/`@return`/call argument/container literal element):

```trust
g : Optional<Int32> := 5;
x : Optional<Int32> := _;        # std::nullopt
f(a : Optional<Int32>): Void;
f(_);                            # empty optional as an argument
h(): Optional<Int32> := { @return _; };
xs : Vector<Optional<Int32>> := [1, _,];    # contextual wrapping of literal elements
```

For non-wrapper targets (e.g. `Int32`) `_` is a compile-time error with a diagnostic naming the
target type. The same rule applies to `shared`/`weak`/`unique` (`@return _;` and an `_` argument
produce an empty wrapper, not `return;`/invalid C++).

## Difference from TypeScript

In TypeScript `x?: T` is `T | undefined`, and union types are flattened: there is no
distinct `Option<Option<T>>`. In TrustLang the target type is `std::optional<T>`, which does
**not** flatten. Nesting is expressed only explicitly as `Optional<Optional<T>>`, and the
arity of `Optional` is always one.