---
title: Functions
weight: 6
tags: [types]
---

A function is declared by the [object creation operators](../operators/create/): `name(args): Ret := { ... };`;
argument and return types follow the names (`arg:Type`). A type method is called through a dot —
`x.f(y)`; a free function — by a plain call `f(x, y)`; the explicit method form is `X::f(x, y)`. Adding
new members and replacing existing ones without changing the class definition is described in
[Class extension](class/#class-extension).

## Principal differences from C++

- **Declaration:** `f(args): Ret := { ... };` — the return type follows the parameters, not precedes the name.
- **Named and optional parameters:** a call `f(.width=640, .height=480)`, a default value
  `x:Int32 = 480` — C++ has only positional/default arguments.
- **Purity and effects are attributes with automatic inference** from the body: `@[func_pure@]`/`@[func_const@]`,
  `@[noexcept@]`, `@[noreturn@]`, `@[willreturn@]` (C++ infers none of these).
- **Coroutines** are marked by the `@[coroutine@]` attribute, the frame type is declared explicitly
  (`AsyncTask<T>`, etc.); the marker is an attribute, not `co_*` in the body.
- **Lambdas** `[captures](params): Ret { ... }`; there is no `[=]`/`[&]`/init-capture; a reference
  capture is controlled by lifetime analysis (escape is an error).
- **Function type** `:Function<:Ret, :P1, ...>` — the return type is the first argument.
- **Function address** — only an explicit `&f` (a bare function name is not a value).
- **Overload resolution is always done by the compiler** (even for a single signature); the C++ name of
  a function is not mangled, and the selected signature is bound by explicit argument casts.
- **Type sets** `:A + :B` / `:A - :B` and a set value (a closed `std::variant`) — no C++ analogue.
- **A user alias** (`MyInt ::= :Int32`) is a separate nominal type, not a transparent typedef.
- **`:Any`** is a concrete type with a runtime tag; it is not converted implicitly to a concrete parameter.

## Ordinary functions {#func}

```python
hello(str:StrChar) := { @print("call: {}\n", str); };
add(a:Int32, b:Int32):Int32 := { return a + b; };
```

The function body is a code block in the namespace of its definition; when there is no return value the
return type is omitted (`Void`).

## Named and optional parameters {#named-params}

```python
func(width:Int32, height:Int32 = 480) := { ... };
func(.width=640, .height=480);     # named call: order does not matter
func(640);                         # positional form with the default substituted
```

- `.name` in a call is a named argument; `.name:Type` and `.name:Type = default` are the definition form
  (the dot protects the name from macro substitution and does not affect name matching).
- Required parameters come first, then those with default values; a trailing `...` allows an arbitrary
  number of arguments.
- A default value may reference only **previous** parameters (`f(a, b = a + 1)`); an omitted parameter
  can be skipped at any position of a named call.
- Through a variable/`:Function` (`std::function`) defaults are erased by the type — all arguments must
  be passed.

## Pure functions and effect attributes {#pure}

Purity is expressed by declaration attributes: `@[func_pure@]` (reading global variables is allowed),
`@[func_const@]` (reading global state is forbidden), `@[comptime@]` — compile-time evaluation. The
compiler **automatically infers** the strongest proven attribute from the body (including transitive
calls) for C++-safe cases; manual attributes are checked for consistency with the body (diagnostic
`-Wfunc-attr-mismatch`, an error by default). Arguments passed to a pure function by reference are
always immutable. Manual `func_const`/`func_pure` require an explicit non-`Void` return and do not apply
to a constructor/destructor.

### Effect attributes inferred from the body {#effect-attrs}

- `@[noexcept@]` — the body cannot throw an exception (C++ `noexcept`);
- `@[noreturn@]` — the body never returns control (C++ `[[noreturn]]`);
- `@[willreturn@]` — every path returns control (an analysis fact, no C++ attribute).

The inference of these attributes is conservative; manual ones are checked against the body
(`-Wfunc-attr-mismatch`). `func_const`/`func_pure` are incompatible with `@[noreturn@]`.

## Type sets {#type-sets}

A type set (`:A + :B` / `:A - :B`) is a **bound** language for type parameters (in a parameter position a set
is expanded into a hidden type parameter with this bound). Full description — composition rules, named
interfaces, parameter/value positions — in [Type constraints](constraints/#type-sets).

### A set as a value type {#type-set-value}

A set in a value position (variable/field/return) is a closed `std::variant` ("exactly one of"); `match(x)`
compares the variant index without RTTI. Details — in [Type constraints](constraints/#type-set-value).


## Generic functions {#generic}

Generic programming — type parameters `<T>`, inference of type arguments from arguments and from the
call target type, the explicit form `:f<:T>(...)`, type packs `<T...>`, generic methods, operators and
lambdas — is a separate capability with its own full description:
[Generic programming](generics/).

## Coroutines {#coro}

A coroutine is a closure function able to suspend and resume execution. The marker is `@[coroutine@]`;
the frame type is declared explicitly and is the coroutine API:

| Frame type | Return/transfer |
|---|---|
| `AsyncTask<T>` (`trust::Task<T>`) | one `T`: `return` → `co_return` |
| `AsyncGenerator<T>` | `\|^\| v \|^\|` → `co_yield`; consumption via `next()` |
| `SyncGenerator<T>` | `\|^\| v \|^\|` → `co_yield`; synchronous iteration |

`|*| v |*|` is the `co_await` expression (the result is the operand's awaited type); `|**| (a, b)`
(`when_all`) and `|***| (a, b)` (`when_any`) are combinators; task cancellation is `OperationCancelled`.
`await`/`yield` outside `@[coroutine@]` and a coroutine without a frame type are errors. See
[Multithreading and asynchrony](../safety/concurrency/) for details.

## Lambdas {#lambda}

```python
f := [](x:Int32):Int32 { return x * x; };
y := ( [](x:Int32):Int32 { return x * x; } )(5);    # immediate call
```

- **Captures** are only names of local automatic variables and parameters: `[x]` copies the value,
  `[&x]` is an alias (changes are visible to the source), `[]` — no capture. Global/static variables are
  visible in the body by name and are forbidden in the capture list. Implicit capture `[=]`/`[&]`,
  init-capture `[name = expr]`, typed capture `[name:Type]` are not supported.
- **Lifetime of a reference capture:** while the lambda is alive, the captured local source cannot be
  mutated/moved; passing the lambda as an argument, returning it, storing it in a field or an outer
  variable is an escape (an error). Model — [View invalidation analysis](../safety/dependent/).
- **Return type** with an omitted annotation is inferred from `return` values; mixing value/void or
  irreducible types requires an explicit annotation.
- **Function type**: `:Function<:Ret, :P1, ..., :T...>` — the first argument is the return type, the
  rest are parameter types, a trailing `:T...` is variadic (`...` in C++). Defaults are not part of the
  function type. Signature mismatch and wrong arity are compile errors.
- An ordinary lambda is a `:Function<...>` value (`std::function`); a **generic lambda**
  `<T> [](x:T):T {...}` has its own nominal closure type (a named class with a template `operator()`),
  infers `T` on a call and is not convertible to `:Function<...>`.
- **Immediate call:** `( lambda )(args)` (the wrapped form; the direct form `[](x){...}(5)` is an error).
- **Function address:** the explicit operator `&` (`spawn(&body, ...)`); the type is a function pointer
  `Ret(*)(Args...)` inferred from the declaration. A bare function name is not a value; an ambiguous
  address of an overload is diagnosed; a generic function is addressed explicitly `&:f<:T>` or inferred
  from the target type (`:Function<...>`).

## Function overriding and overloading {#redefinition}

### Overriding {#overriding}

A subclass method implementing a superclass method; also allowed for ordinary functions (overriding by
name, arguments must be compatible). A function with the immutability mark (`^`) is `override final`.

### Overloading {#overload}

Several functions with one name and different signatures; the variant is chosen statically by argument
types: an exact match is preferred over a numeric widening, `:Any` accepts any type with the lowest
priority, incomparable best candidates — `ambiguous`. Overloading by the return type alone is impossible.
Operators are overloaded by the same algorithm — see [Operator overloading](class/#operators).

### C++ names and signature identity {#signature-identity}

- **`:Any`** is a concrete type (carrier `trust::Any`): it is not converted implicitly to a concrete
  parameter; an explicit conversion is `:T(expr)`/`(expr):T` (runtime check, mismatch — exception). `:Any`
  remembers the exact trust type of the value (`shared<T>` and `T` are different runtime tags).
- The C++ name of a function is the trust name as is (not mangled); the overload is chosen by the C++
  ABI by signature, and the compiler fixes the choice with explicit argument casts.
- A user alias (`::=`) is a separate nominal type (wrapper `Nominal`), so `f(a:MyInt)` and `f(a:Int32)`
  are different overloads; a call without an annotation/cast may be ambiguous.

The current implementation boundaries are in
[Implementation status and limitations](../status/).
