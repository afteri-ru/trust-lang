---
title: Functions
weight: 6
tags: [types]
---

A function is defined by the [object creation operators](../operators/create/); the function name must
comply with the [naming rules](../syntax/naming/) and end with parentheses. The body of an ordinary
function is a [code block](../syntax/concept/#block) located in the namespace of its definition.

The type is specified for the arguments and for the return type (`arg:Type`).

A type method is called through dot notation — `x.f(y)`; a free function is called normally — `f(x, y)`.
The explicit method form is `X::f(x, y)`. Adding new members and replacing existing class members
without changing the class definition is described in [Class extension](class/#class-extension).

## Sets of allowed types {#type-sets}

> **Implemented.** Declaring a set (`Name ::= :A + :B`) creates a type of its own: sets are interned by
> composition (a named set and the equivalent inline set yield the same type), and the declaration name is
> available as a type name. A set in a **parameter** position (free function or METHOD) is expanded into a
> **hidden type parameter with the set as its bound** (`f(x:combi)` ≡ `<T:combi> f(x:T)`; the call is
> resolved by type-parameter unification); in C++ this is one template, not N overloads (set exclusions
> cannot be expressed in C++). A set in a **return** position is a value type (see below); if its composition
> MATCHES a parameter set, it is the hidden parameter `T` itself (positional matching).

### A set as a value type {#type-set-value}

A set in a **value** position (type of a variable/field/return) is materialised as a **closed
`std::variant`** (a sum, "exactly one of"): each branch head type becomes a variant alternative. This
unifies the **explicit** form and the **automatic** inference when a single variable ends up with
incompatible types — instead of the erased `:Any` (the carrier `trust::Any` remembers the value's trust type, but
the check happens at runtime)
and without its overhead:

```python
x : (:Int32 + :StrChar) := 1;   # std::variant<int32_t, StrChar> x
x = "s";                        # x.emplace<StrChar>("s")
match(x) ~ {                   # compares the TYPE (the variant index), no RTTI
    case(:Int32) { ... };
    case(:StrChar) { ... };
};
```

Exclusions (`-`) and structural relations (`~~`/`<~`) are analyser-side and do not affect the value
representation (a structural branch expresses a bound/interface, not a value type — using it as a value is
diagnosed). A type-group change in one variable/field is an **error by default** (diagnostic
`-Wwiden-variant`); automatic widening to a closed variant is enabled explicitly
(`-Wwiden-variant=warning`); an **open/erased** set still requires an explicit `:Any`.
Related record types (a base and a derived class) in one variable are **not reduced to the base**: by-value
storage of the base would slice the value on copy, so such inference is an error requiring an explicit
annotation (arithmetic types are still reduced by width).

Several allowed types are specified by a **type set** — the operators `+` (union of chains) and `-`
(exclusion of subtypes inside a chain). A set is defined once as a named type:

```python
combi ::= :Int32 + :Float64;   # named set: two DIFFERENT chains (integers and float)
```

A type set is the language of **bounds**: it defines the **admissible set** of types, so bounding is
**not only narrowing**. Inside the bound expression `+` **widens** the set (union of chains), while `-`
**narrows** it (exclusion of subtypes inside a chain); membership is checked as `X ∈ Bound` (for a
single-branch bound this is the upper bound `X <: Root`). The same bound language is used for type-parameter
bounds (`<T:Integer>`, see [Generic programming](generics/)).

A function whose parameter has a set type is **expanded into a hidden type parameter with that bound**
(`f(x:combi)` ≡ `<T:combi> f(x:T)`); the call is resolved by **membership** of the argument type in the
set — by the chain head types minus the exclusions. In C++ this is one constrained template. Exclusions
`-` are a **lexical constraint of the TrustLang analyser**, not a C++ property: they must NOT be expressed
in the generated C++ — membership and exclusions are checked entirely at analysis time, and the generated
C++ must correctly handle the code that has already passed the check:

```python
sq(x:combi):Float64 := { return :Float64(x) * :Float64(x); };   # ≡ <T:combi> sq(x:T):Float64

sq(:Int32(3));    # Int32 is a member of the set: T = Int32
sq(:Int64(3));    # error: Int64 belongs to no chain of the set
```

A set can also be specified **inline** — directly in the type position (the sigil `:` goes immediately before `(`):

```python
sq2(x:(:Int8 + :Float64)):Float64 := { return :Float64(x) * :Float64(x); };
```

The same set in several parameters means **the same** hidden type parameter (the arguments must have
one common type); two DIFFERENT sets in one signature would need combined dispatch and are forbidden.
A set in a **return** position is a value type (a closed `std::variant`, see above); if its composition
MATCHES a parameter set, the return type is the hidden type parameter `T` itself (positional matching).
A set in a **method** parameter is supported by the same expansion into a hidden type parameter (a method
call is resolved by type-parameter unification).

**Rules and restrictions:**

- A branch starts with a head type (`+`); `-` applies to the head type of ITS OWN branch and must be
  **strictly narrower**: `:Int16 - :Int8` is allowed, while `:Int8 - :Int16` (wider) and
  `:Int16 - :Int16` (equal) are not.
- **Branch heads must come from DIFFERENT chains** (incomparable): no head type may be contained in
  another — neither "narrower after wider" (`:Integer + :Int8`) nor "wider after declared" (`:Int8 + :Integer`).
  Otherwise the choice of a chain for a concrete type would be ambiguous; with this rule the "sorting by
  size" comes naturally and the member choice at a call is unambiguous. A violation is an **error**.
- **Branch order is not part of the type:** a set is a commutative union, so `:Int8 + :Float64` and
  `:Float64 + :Int8` are the SAME bound type (a named set and an inline set with the same composition too).
  Chain selection at a call is by the head types **minus the exclusions**: an argument must be a subtype of
  its chain's head and must not fall into any of that chain's exclusions.
- In a prototype, **no more than one distinct set** is allowed (an error); the same set can be used in
  several positions and then means **the same** type parameter.
- A set in a **method** parameter is supported: the method's hidden type parameter is resolved by
  type-parameter unification at the call (like free generic functions).
- A set in the return is a **value type** (`std::variant`), like a set in a variable/field position; if its
  composition MATCHES a parameter set, the return type is the hidden type parameter `T` itself (positional
  matching), not `std::variant`.
- An inline set is **only a type**, not an expression (it cannot be assigned/passed as a value).
- The members of a set can also be **composite (template) types** (`vector<Int32>`).

At the syntax level, *TrustLang* supports several kinds of functions.

## Ordinary functions {#func}

An ordinary function is not limited in the C/C++ sense: it can contain conditions, loops, calls of other
functions, etc. It is created by the operator `:=`:

```python
hello(str:StrChar) := {
    @print("call: {}\n", str);
};

@main() := {
    hello("Hello, world!");
};
```

## Named and optional parameters {#named-params}

**Named parameters** allow passing arguments by name (with the prefix "."), rather than by position:

```python
func(width:Int32, height:Int32) := { ... };

func(.width=640, .height=480);
func(.height=480, .width=640);  # the order does not matter
```

The same dot sigil is allowed in a **declaration**: `.width:Int32` declares the parameter `width` (the dot
protects the name from a macro and does not affect matching by name); `.height:Int32=480` declares a parameter
with a default value.

The name of a named argument is not shadowed by a preprocessor macro (see
[Naming of objects](../syntax/naming/)).

**Optional parameters** have a default value and can be omitted when calling: the name of the argument
is separated from the value by the sign `=`. First the mandatory parameters are listed, then those with default
values. A function that allows an arbitrary number of arguments ends the parameter list
with an ellipsis `...`.

> **Default semantics:** a default value may reference only **earlier** parameters
> (`f(a:Int32, b:Int32 = a + 1)`); a self/later reference, a reference to `self` (the accessor is
> evaluated outside the object) and a reference to another parameter in a lambda default argument are
> diagnostics. A parameter with a default can
> be omitted **at any position** in a named call: the compiler substitutes the declaration's expression
> into the correct slot (a full argument list), and compiler calls a generated accessor of the
> declaration (for a dependent default the accessor takes the values of earlier parameters). An explicit
> argument referenced by a default and a default slot referenced by other defaults (a default→default
> chain) are evaluated exactly once. The default value is compiled in the
> declaration context (including cross-module) and is not wrapped by overflow
> checks. Free functions, methods, generic functions (a default slot does not participate in template
> argument deduction), ``/`[]` operators, native functions/methods and
> declared constructors (including `:T(...)`; a record-template constructor requires a concrete target
> type — `:Box<Int32>(...)` or a typed variable) are supported; an immediately invoked lambda (IIFE) uses an
> inline expression. Through a variable/`:Function` (`std::function`) defaults are erased by the type, so
> all arguments are required. Named arguments of a constructor without a declared constructor mean
> **aggregate field initialization** (`:C(.b=2, .a=1)` → C++20 designated initializers; mixing positional
> and named is forbidden, omitting a field without a default value is an error, a target standard below
> C++20 is a diagnostic). See [Status](../status/).

## Pure functions {#pure}

A pure function has no side effects: it returns a result only from its arguments and does not
change the state of the program. Purity is expressed by declaration **attributes**: `@[func_pure@]` →
C++ `__annotation_of__((pure))` (reading global variables is allowed), `@[func_const@]` →
`__annotation_of__((const))` (reading global variables is forbidden), `@[comptime@]` — compile-time
evaluation. The compiler **automatically infers** the strongest proven attribute (`func_const` or
`func_pure`) from the body analysis, including transitive calls; an automatically set attribute
carries the "set automatically" flag (`manual=false`). Automatic inference is limited to C++-safe
cases: scalar parameters/return, not a template, not `@[virtual@]`/`@[override@]`, the body cannot
throw (checked arithmetic, `throw`, index-bounds checks and native calls block inference), and the body has no non-scalar
values/copies (`String`, containers, `:Any`, records) — their construction/copy in C++ may throw.
Calling a virtual method or a method through a generic/structural receiver is opaque: the body of
the statically selected implementation is not a contract (the actual implementation is determined by
the dynamic type). **Manually** set attributes are checked against the body analysis (global
reads/writes, writes through references/`$0`, possible `throw`, virtual calls, non-scalar body
values); a contradiction is
the `-Wfunc-attr-mismatch` diagnostic (**error** by default, can be disabled). If the body calls
opaque code (native/import) and therefore cannot be proven, the informational `-Wfunc-attr-unverified`
warning is reported. A contradicted manual
attribute is **not removed** (user code is inviolable): it stays on the node and is materialized in
C++; when the severity is lowered (`warning`/`ignore`), the consequences are the programmer's
responsibility. Exceptions fully caught inside `try` are still treated as a possible `throw`
(exception types are not modelled — conservative). The notion of purity also includes the
requirement of immutability of arguments by reference (see [Naming of objects](../syntax/naming/)).
The `:-` operator is a name alias and `::-` is a type alias (see
[Module hierarchy](../syntax/hierarchy/#func-alias)).

Manual `@[func_const@]`/`@[func_pure@]` require an **explicit non-void** return and do not apply to a
constructor/destructor: C++ rejects `__annotation_of__((const/pure))` on `void`. `func_const` also forbids
reading **through a reference parameter** (C++ `const` does not allow examining pointed-to data — the
compiler may optimize such a read away); reading receiver fields (`$0`) is allowed and inference then
yields `pure`, not `const`. `func_const`/`func_pure` are **incompatible** with `@[noreturn@]` (g++
rejects the pair); when both `func_const` and `func_pure` are present, only the stronger
`__annotation_of__((const))` is generated.

### Effect attributes inferred from the body {#effect-attrs}

Besides purity, the compiler infers three more function contracts from the body (through the same
effect and exit-path analysis; an automatically set attribute carries the `manual=false` mark):

- `@[noexcept@]` → C++ `noexcept`: the body cannot throw an exception. Inference uses the same
  C++-safety criteria as purity;
- `@[noreturn@]` → C++ `[[noreturn]]`: the body never returns to the caller (every path throws or
  loops forever). Inference is conservative: only when no return/fall-through path is provable;
- `@[willreturn@]` — the contract "every path returns to the caller". There is no C++ source-level
  counterpart (the IR attribute `willreturn` belongs to LLVM), so the attribute is **not generated**:
  it is an analysis fact for diagnostics and a future LLVM backend; inference is conservative (no
  loops, no uncaught throws, no calls).

An unnamed `%| value |%` raises an exception: compiler generates `throw ...`, so
the analysis treats such a path as a **throw**, not a return. Manual `@[noexcept@]`/`@[noreturn@]`/
`@[willreturn@]` are checked for contradiction with the body (`-Wfunc-attr-mismatch`, error by
default, disableable) and are not removed; these attributes apply only to a named function/method and
are incompatible with `func_const`/`func_pure` on the same declaration (`noreturn` + const/pure is
invalid C++).

## Generic functions {#generic}

A function can be parameterized by types: `<T> identity(x: T): T := { return x; };`.
Type arguments are deduced from the actual call arguments, and parameters that occur in the return
type (including only there) are also deduced from the target type of the call (a variable/field
annotation, assignment to an explicitly typed target, an explicit cast `:T(expr)`, a call argument
with a concrete parameter type, a declared return type). Explicit type arguments use the form
`:f<:T>(...)` (`:id<:Int32>(5)`). C++ code is generated as `template <typename T>` with explicit
substitution of the deduced arguments (`c_identity<int32_t>(...)`).

A templated **native import** declares a generic alias to a C++ function template:
`<T> run(t: AsyncTask<:T>): T := %trust::sync_wait...;` — no C++ function is generated, the call
is rewritten to `trust::sync_wait(...)`, and the result type is deduced by unification.

### Type packs (`<T...>`) {#packs}

A function can accept a variable number of types: `<T...>`. The pack parameter is declared as a
trailing `xs: T...`; C++ code is generated as `template <typename... T>` and `T... xs`.
A call substitutes concrete types: `count()` → `c_count()`, `count(1:Int32)` →
`c_count<int32_t>(1)`, `count(1:Int32, 2:Int32)` → `c_count<int32_t, int32_t>(1, 2)`.

C++ `std::tuple` is **not a built-in synonym**: it is declared by the user/library as a native
class template:

```trust
@include("tuple")
<T...> StdTuple ::- %std::tuple<T...> { };

<T...> makeStdTuple(xs: T...): StdTuple<T...> := %std::make_tuple...;
```

`StdTuple<...>` is an FFI type (`std::tuple<...>`); it does not have the features of the built-in
`Tuple(...)` (element names, literal, destructuring). The built-in `Tuple` is not a template:
`Tuple<...>` is an error.

Current limitations:

- generic methods **are supported** (both static `@::name` and instance `.name`);
- generic operators **are supported**: the member form in a class body and the free form with its own
  `<T>` (`<T:Bound> _eq_(a:T, b:T)`). A free generic operator must have a parameter whose bound is a
  user-defined type (module isolation of free operators); a type pack in an operator declaration is
  not supported;
- generic lambdas **are supported** in the form `<T> [](x:T):T {...}`. A generic lambda value has its
  own **nominal closure type** (a named closure class with a templated `operator()` in C++; no `auto`):
  a call deduces `T`; assignment between different lambdas is an ordinary type mismatch (nominal
  typing), and conversion to `:Function<...>` is rejected (templated call operator). Captures and default
  arguments in a generic lambda are not supported. Type packs/type sets in a lambda signature
  are explicit errors;
- a generic function as a value/pointer **is supported**: explicit instantiation `&:f<:T,...>`
  (including value arguments `&:getn<5>` and type packs `&:f<:A,:B>`) and type-argument deduction from
  the **target type** (`f :Function<:Int32,:Int32> := &id;`, the synonym `:Handler ::- :Function<...>;`,
  `@[reftype("ptr")@] Function<...>`, a function argument/return); without explicit arguments and a
  target type a deduction error is reported. The result is a function pointer `ptr<Function<...>>`
  (C++ `&name<args>`); the target type selects an overload (an overloaded name without a target is
  an ambiguous error), and the argument target type is propagated in every call form (named/positional
  arguments of a free function, method, constructor, call operator); a static method is addressed as `&C::st`;
- a type parameter that occurs in the return type is deduced from the target type of the call (a
  variable/field annotation, a declared return); without a target (`r := make`) it is a deduction error;
- arithmetic/field access on `T` without constraints is not supported;
- only one trailing pack is supported; non-trailing packs, zip of several packs, fold/sizeof,
  pack values in a function body and pack parameters in class templates are not supported
  (explicit diagnostic);
- `Array<T...>` is invalid: `Array` is parameterized by a type and a dimension.

## Generic methods {#generic-methods}

Type parameters are also allowed on methods — both an **instance** member (`.map(...)`) and a
**static** member of a native class (`@::create(...)`). Type-argument deduction is the same as for
free generic functions. A static member's C++ name is not mangled, so the deduced arguments are
generated explicitly: `Cls::create<F, Args...>(...)`. A method's type parameters are combined with those
of its owning type (positionally, after the class parameters).

```trust
@[include("@stdlib/thread.hpp")@]
ThreadJob ::- %trust::ThreadJob {
    <F, T...> @::create(fn: @[thread@] F, args: T...): ThreadJob := ...;
};
# call: ThreadJob::create(&body, d) → trust::ThreadJob::create<..., AccessShared<...>>(...)
```

## Coroutines {#coro}

A coroutine is a closure function capable of suspending and resuming execution (cooperative
multitasking). The coroutine marker is the `@[coroutine@]` attribute (not the presence of a `co_*`
operation, as in C++); the frame type is declared **explicitly** (it *is* the coroutine API):

| Frame type | C++ | Return / transfer |
|---|---|---|
| `AsyncTask<T>` | `trust::Task<T>` | one `T`: `return` → `co_return` |
| `AsyncGenerator<T>` | `trust::AsyncGenerator<T>` | `\|^\| v \|^\|` → `co_yield`; consumed via the C++ API `next()` |
| `SyncGenerator<T>` | `trust::SyncGenerator<T>` | `\|^\| v \|^\|` → `co_yield`; synchronous iteration |

`@[coroutine@] f:Int32` is an error: a coroutine function must return a frame type (a type/template
marked `@[coroutine@]`). `|*| v |*|` is an **expression** `co_await`: its result has the type of
`awaitedTypeOf` of the operand (`T` for `AsyncTask<T>`); the operand must be awaitable (a frame with
`@[coroutine(awaitable)@]` or an `@[awaitable@]` type), and a frame operand is consumed
(`std::move`). `await`/`yield` outside `@[coroutine@]` is an error. The combinators `|**| (a, b)`
(`when_all`) and `|***| (a, b)` (`when_any`) await a set of tasks. Task cancellation is
`OperationCancelled` (an explicit error at the await point). See
[Multithreading and asynchrony](../safety/concurrency/) and [Status](../status/).

## Anonymous functions {#anonymous}

An anonymous function is declared at the place of use and does not get its own name (a unique
identifier). In *TrustLang* an anonymous function is specified by a [lambda expression](#lambda).
An ordinary lambda is a functional-type value (`std::function<...>`); a **generic lambda** has its
own **nominal closure type**, generated in C++ as a named closure class (a functor with a templated
`operator()`), and the type is computed by the compiler (`auto` is not used).

## Lambda expressions (closures) {#lambda}

A lambda expression declares an anonymous function at the place of application:

```python
[ captures ] (params) : Ret { body }
```

- **`captures`** — the capture list: only **names** of local automatic variables and parameters of the
  enclosing function. A by-value capture `[name]` copies the value; changes to the copy inside the lambda
  are not visible to the source (C++ `mutable`). A reference capture `[&name]` is an alias to a local
  variable/value parameter (inside the body the name is used as a value). Empty brackets `[]` — no
  capture. Global/static variables are forbidden in the capture list (they are visible in the body by
  name). Smart handles (`shared`/`weak`) are captured by value `[name]`; `[&*x]`/`[&?x]`/`[&!x]` and
  a reference capture of `unique` are errors.
- **`params`** — parameters like those of an ordinary function (`x:Type`, the type is optional);
  signature checks (defaults, unique names, return ref markers) are the same as for a function.
  Own type parameters are given by the `<T>` prefix (a generic lambda); type packs and type sets in a
  lambda signature are explicit errors.
- **`: Ret`** — the return type; when the annotation is omitted the type is **inferred** from the
  `return` values (all branches; no value-return -> `Void`). Mixing value/void, non-unifiable types and
  a trust type with conditions require an explicit annotation — otherwise an error (no silent
  `void`/`Any`).
- **`body`** — the code block `{ ... }`; the value is returned via `return`.

A lambda value has its own closure type (nominal) and can be stored/passed; in an explicitly typed
`:Function<...>` target / `std::function` parameter it is initialized by conversion (monomorphic
signature only). Returning a value —
as in an ordinary function (`return` / the named form); a lambda internally has its own return
label:

```python
f := [](x:Int32):Int32 { return x * x; };
y := f(5);
```

### Functional type {#function-type}

The type of a callable value is written as `:Function<:Ret, :P1, ..., :T...>`: the **first** argument is
the return type, the rest are parameter types; the trailing `:T...` is variadic (`...` in C++). The name
`Function` is reserved. Parameter defaults are not part of the functional type: when calling through a
variable/`std::function` all arguments are required, while defaults apply only to an immediate inline
call `( lambda )(args)`.

```python
apply(f :Function<:Int32, :Int32>, x :Int32) : Int32 := { return f(x); };
y := apply([](n:Int32):Int32 { return n * n; }, 6);   # 36

# (Int32) -> Float64: the first argument is the return type
conv :Function<:Float64, :Int32> := [](n:Int32):Float64 { return :Float64(n); };
```

A signature mismatch on initialization/assignment/passing/return and a wrong arity/type on calling a
functional value are explicit compiler errors (before C++).

### Reference capture and lifetime {#capture-reference}

`[&x]` is an alias: changes through the lambda are visible in the source. While the lambda value is
alive, the captured local source **must not be mutated/moved** (`-Wdependent`); passing such a lambda
as a value argument, returning it, storing it into a field/outer variable and launching it in a thread
is an **escape** (`dependent-escape`): use a by-value capture `[x]` or invoke the lambda where it is
declared. The source must be initialized at the lambda creation point. The model and its limitations
are described in [Dependent view invalidation analysis](../safety/dependent/).

### Immediate call {#iiife}

A lambda can be called immediately after its definition. The canonical form is the **wrapped** one:

```python
y := ( [](x:Int32):Int32 { return x * x; } )(5);
```

The direct form `[](x){... }(5)` (without wrapping) is **not supported** and produces an error with a hint
to use `( lambda )(args)`. Argument arity and types of an immediate call are checked by the compiler;
defaults of the inline lambda are available there.

### Not supported

An implicit capture `[=]`/`[&]`, an init-capture `[name = expr]`, a typed capture `[name:Type]`, a
reference capture of a smart handle (`[&*x]`/`[&?x]`) or of `unique` (`[&!x]`), and a capture of the
receiver `$0`, a function, a type name, a global/static variable, type packs and type sets in the
signature — are **not supported** and produce a precise diagnostic.
"A closure by definition cannot be a pure
function" — purity checking for closures is not implemented (purity is set by declaration attributes).

### Function reference (address) {#function-address}

A function is passed as a value by an **explicit reference** — the `&` operator before the function
name (`spawn(&body, …)`). The type of such a value is a **pointer to function** (`Ret(*)(Args...)`):
it is deduced from the function declaration and generated to C++ as `&<C++-name of the declaration>`;
the overload is chosen by the context (target type), and an ambiguous address of an overloaded
function is diagnosed.

- a bare function name is **not** a value — the explicit `&` is required;
- the address of an overloaded name is ambiguous and diagnosed as an error; the address of a generic
  function is resolved either explicitly (`&:f<:T,...>`) or by deducing type arguments from the target
  type (a `:Function<...>` annotation/synonym, a pointer-to-function target, an argument or a return);
  for a non-generic function `&:f` without `<...>` is also accepted; `&:Type` (address of a type) and
  `&:` with a non-function name are diagnosed;
- a function pointer can be passed as an argument of a generic function: the type parameter binds to
  the reference kind (`<F, T...> spawn(fn: F, args: T...)`);
- a lambda is a value of the functional type (`std::function<...>`); both forms are accepted where a
  callable is expected.

## Redefinition and overloading of functions {#redefinition}

Since *TrustLang* allows calling native C/C++ functions directly and making
[C++ code inserts](../syntax/concept/#block), the redefinition and overloading of functions have their own specifics.

- **Overriding** — the implementation by a subclass method of a method declared in the superclass
  (a fundamental principle of OOP).
- **Overloading** — the creation of several functions with the same name but a different set of
  parameters; the required variant is selected at compile time by the parameters.

### Overriding {#overriding}

Overriding is allowed not only for class methods, but also for ordinary functions (a mechanism similar
to `LD_PRELOAD`, implemented by the means of the language itself). For a function to be overridable, an
immutability attribute must not be specified at its creation. If a superclass declared a method mutable
(virtual), and a subclass implements it with an immutability attribute, this is equivalent to `override final`
(without further overriding):

```python
base::func() := { ... };   # virtual
class1::func() = { ... };  # override
class2::func^() = { ... }; # override final
```

Overriding goes **by the function name** without taking arguments into account, however the new function must have
arguments [compatible](generics/) with the argument types of the original function.


### Overloading {#overload}

Overloading — several functions with the same name and **different signatures** (a set of parameter types);
the required variant is selected **statically** at compile time by the types of the arguments. An exact duplicate
of a signature is an error; if there is no suitable variant — the `no matching overload` error; if several
variants are incomparable — `ambiguous`. Overloading on the return type alone is impossible (C++ cannot
distinguish such functions): such a declaration is diagnosed as a duplicate.

Operators are the same kind of system functions (`_eq_`, `_getitem_`, `_call_`, ...): their
signature sets are resolved by the same algorithm (see [Operator overloading](class/#operators)).

Overloading of **free functions and methods** of user classes/Struct is supported:

```python
f(a:Int32):Int32 := { return a + 1; };
f(a:Int64):Int32 := { return 100; };

@main() := {
    x : Int32 := 5;
    @print("{}\n", f(x));        # f(a:Int32) selected
    @print("{}\n", f(7:Int64));  # f(a:Int64) selected
};

:C ::= :Class{
    base:Int32 := 10;
    f(a:Int32):Int32 := { return a + 1; };   # overloading of a METHOD
    f(a:Int64):Int32 := { return base + 90; };
};
```

The variant is selected by the types of the arguments: an exact match is preferable to a numeric widening
(promotion/conversion); a parameter of `:Any` accepts any type (the lowest priority); with several
incomparable best ones — `ambiguous`.

`:Any` is a **concrete type** (carrier `trust::Any`). A `:Any` parameter accepts any type with the lowest
priority; an `Any`↔`Any` match is exact. An `Any` value is **not** implicitly converted to a concrete
parameter (such a pass is an overload-resolution error). Explicit call-site conversion is the typed
construction `:T(expr)` / `(expr):T`: for an Any operand the code generator generates `trust::any_to<T>`
(a runtime check; a mismatch throws, never a silent fallback). In a generic function a bare type
parameter (`<T> f(x:T)`) may be deduced as `:Any` (`T := Any`); for a structural parameter (`Array<T>`)
an `:Any` argument does not match structurally.

**Exact runtime tag of `:Any`.** `:Any` remembers the exact trust type of the stored value, so
`shared<T>` and `T` are **different** runtime tags. A safe cast `~>? :T` from an `:Any` holding
`shared<T>` returns `None` (a tag mismatch, not a crash/UB); store the value (`*b`) or cast to the
shared variant of the type (denoted `~>? :shared<T>` in the documentation):

```trust
b : @[reftype("shared")@] Box := ...;
a : Any := b;
a ~>? :Box;          # None — shared<Box> tag differs from Box
a2 : Any := *b;      # store the Box value
a2 ~>? :Box;         # matches
```

Overloading (the selection of a signature and the admissibility/casting of arguments) for functions and methods is
**always performed by the TrustLang compiler** — even with a single signature too. For native **methods**
the compiler checks both the arity and the argument types; for a native **function** with a single
signature the argument conversion is performed by C++ (overloads of native functions are resolved
by the compiler — see below).

Overloading of native targets is limited by the linkage model. A target without `::` (`%name`) has C linkage
(`extern "C"`) — a C symbol has a single C++ name, so **overloading such a name is forbidden**
(an explicit compile-time diagnostic instead of invalid C++). A target with `::` (`%lib::name`) is overloaded
naturally: the compiler selects the signature (for the result type and argument checking), and
C++ selects the concrete overload from the same argument types — the symbol name is NOT mangled:

```trust
parse(x:Int32):Int32 := %mylib::parse...;    # C++ symbol (C++ linkage)
parse(x:StrChar):Int32 := %mylib::parse...;  # overload of the same C++ name
```

### C++ names and signature identity {#signature-identity}

The C++ name of a function/method is derived from the **declaration identity**: `c_<name>` + a
deterministic suffix of the positional signature (builtin representation aliases are resolved, a
user alias stays nominal — see below; template parameters are encoded by their position in the
declaration list). The suffix is a projection of the SAME segment identity used by duplicate checks
and overload selection (one implementation: `FunctionIdentity`). The suffix is applied **always**
(except the entry function, operators and native names), therefore:

- overloads do not depend on whether the name is overloaded in the current file/scope;
- a forward declaration and the definition of one function get one C++ name; a consistent rename of
  a template parameter (`<T> f(T)` → `<U> f(U)`) is allowed;
- declarations that differ in the positions of the used template parameters (`<T,U> g(T,U)` and
  `<U,T> g(T,U)`) are different overloads;
- a template parameter that does not occur in the signature is diagnosed (it cannot be deduced at a call).

Positional canonicalization matches the C++ `[temp.over.link]` rule: template parameter **names** are
not part of the identity, so a consistent rename (`<T> f(T)` ↔ `<U> f(U)`) is one declaration; use
**positions** are, so `<T,U> g(T,U)` (pattern `(1,2)`) and `<U,T> g(T,U)` (pattern `(2,1)`) are
different function templates (C++ also treats them as distinct overloads; the suffix additionally gives
them distinct C++ names).

**A user alias (`::=`) is a separate Trust type.** In C++ it is implemented with `using`, but for
overloading and identity it is a **new nominal type**: `f(a:MyInt)` and `f(a:Int32)` are two different
overloads (they get different C++ names). Therefore a call without an explicit annotation/cast may be
ambiguous: the literal `1` has type `Int8`, and promotion to `MyInt` and to `Int32` has the same rank
(`ambiguous` diagnostic). Assignment and argument passing between an alias and its base are allowed
as a representation conversion (numeric — by the underlying type). Builtin aliases (`Integer`, `String`, `Byte`, …) are representation aliases and
are transparent. For **native** C++ names (`%lib::f`) aliases are indistinguishable (external C++):
two such declarations with the same C++ signature produce a `duplicate declaration` diagnostic.

Native C++ names (`%lib::f`) are not mangled: C++ selects the concrete overload, so the call
arguments are cast to the declared parameter types.

