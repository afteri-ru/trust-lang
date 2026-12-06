---
title: Generic programming
tags: [syntax, generics]
weight: 50
draft: true
---

Generic programming allows writing algorithms and data structures that
work with different types, regardless of their concrete form. Different languages implement this paradigm
in their own way; a comparative analysis of the approaches in other languages is published in a separate
[blog article](/en/blog/comparison/generics/).

This is type-level metaprogramming in *TrustLang*. [Macros](../syntax/macros/) are a syntactic
extension: they are expanded before the AST and the type system, do not see data types, and do not
replace generic programming.

In *TrustLang*, generics are implemented in the current version through **type parameters** and their substitution in
declarations of native template types and methods of collections/ranges. The "generic
dispatcher function" model with runtime dispatch by types and a separate template syntax is not yet
implemented (see the "What is not implemented" section below). Static generic functions (`<T> f(...)`)
**are** implemented — see the "Generic functions" section.

## Generic functions {#generic-functions}

A function with type parameters (`<T>`, `<T,U>`) deduces them from the argument types at a call site.
In C++ it is emitted as `template <typename T>`, and the call is instantiated with explicit type arguments:

```trust
<T> id(x: T): T := { @return x; };

a  : Int32 := 5;
r  : Int32 := id(a);      # T := Int32 -> c_id<int32_t>(c_a)
v0 : Any := 5;
v  : Any := id(v0);       # T := Any   -> c_id<trust::Any>(c_v0)  (:Any is a concrete type)
```

If nothing can be deduced (e.g. `T` appears only in the return type) it is an explicit error
(`cannot deduce template parameter ...`); a structural mismatch is `no matching overload`.
Type packs (`<T...>`, `xs:T...`) are supported only as a trailing function parameter. The type of
the pack slot may be a type-constructor application over the pack (zip pattern, e.g.
`AsyncTask<T>...`): the pack parameter `T` is deduced from the corresponding argument of each element.

Inside the **body**, a type parameter bounded by a class (`<T:Base>`) *sees* the members of its bound:
fields, methods, `[]` and declared operators are looked up from the head type of the single-branch bound,
while the static type of the value stays the parameter (in C++ — `x.v()`, no cast to the class).
Not supported: named/default arguments for generic functions, explicit template arguments at a call
site (deduction is always automatic). Generic METHODS, generic OPERATORS (member and free with its own
bound) and generic LAMBDAS (`<T> [](x:T):T`; the value is a nominal closure type, a named closure
class in C++) **are supported**. See [Functions](funcs/#overload) for overload resolution details.

## Native template types {#native-template}

A native C++ template type is declared with a prefix of type parameters and a native C++ name
(the `@include` mnemonic adds the attribute `@[include@]` to the declaration):

```trust
@include("vector")
<T> vector ::- %std::vector { };    # declares the type vector<T> with the C++ name std::vector

v: vector<Int32> := [1, 2, 3,];
# → #include <vector>
# → std::vector<int32_t> c_v = std::vector<int32_t>{1, 2, 3};
```

Using `vector<Int32>` (in annotations: declarations, parameters, returns) interns the concrete
instantiation, and the C++ header is included **on-use** — only when the type is actually used. If the
C++ name coincides with a built-in container (`std::vector`/`std::array` for `:Array`), a soft
diagnostic is output, and the type is resolved through the built-in `:Array`. A type argument is written as `Int32`
(with a warning about the sigil `:`) or an explicit type `:Int32`/`:MyClass`/`:MyClass<:Int8>` (nested
templates).

### Type alias to a template

The operator `::=` accepts ONLY a type (a type name, a typed template, `Enum`/`Variant` from a dictionary), not an
arbitrary expression. Therefore an alias to a template is written as a type name:

```trust
copy ::= :vector<Int32>;
x:copy := [1, 2, 3,];
# → using c_copy = std::vector<int32_t>;
```

## Native template classes (forward declaration) {#native-template-class}

A native C++ template class with a member interface is declared via `::=` with type parameters on the left
and an **explicit implementation** `%std::pair<T1,T2>` on the right:

```trust
@include("utility")
<T1,T2> Pair ::- %std::pair<T1,T2> {   # trust-template Pair ↔ std::pair
    first(): T1 := ...;                # Pair<A,B>.first
    second(): T2 := ...;               # Pair<A,B>.second
};

p: Pair<Int32, StrChar> := ...;
# → std::pair<int32_t, std::string> + #include <utility>
```

Both the explicit form (`Pair ::- %std::pair<T1,T2> { ... };`) and the generalized one
(`<T1,T2> Pair ::= <T1,T2> %std::pair { ... };`) are supported. More — [Native types](../types/native/).

## User template classes {#class-template}

A user class can be made templated: the type parameters are specified to the left of the declaration
(`<T>` or `<T,U>`) and are used in fields/methods as ordinary types. The code generator emits a C++
`template <typename T> struct`, and the usage interns the concrete instantiation (`c_Box<int32_t>`):

```trust
<T> :Box ::= :Class{
    value: T := _;
    get(): T := { return value; };
    set(v: T): Void := { value = v; };
};

b : Box<Int32> := Box();     # → template <typename T> struct c_Box { T c_value; ... };
b.set(42);                   # → c_Box<int32_t> c_b = c_Box<int32_t>();
```

A template class can be inherited: `<T> :Derived ::= :Base<:T>{ ... }` → `struct Derived : public Base<T>`.
Type arguments are mandatory (`:Box` without `<...>` is an error). Only type parameters are supported;
value parameters and constraints — no.

### Struct templates (POD)

`:Struct` can also be templated (`<T> :Point ::= :Struct{ x: T := _; y: T := _; }`). The definition
is emitted as `template <typename T> struct Point` **without** `static_assert`: a POD check over a template
is inexpressible and depends on `T`. The check is emitted for a **concrete instantiation**:

```cpp
template <typename T> struct Point { T x; T y; };
Point<int32_t> p = Point<int32_t>(1, 2);
static_assert(std::is_trivial_v<Point<int32_t>> && std::is_standard_layout_v<Point<int32_t>>,
              "trust: Struct 'Point' must be POD");
```

### Constructor of a template class

The constructor is written in the short form `Box(args)` — the C++ name of the instantiation is taken from the target type
of the context (the annotation of the variable/the type of the LHS of the assignment), therefore an empty list also works. Or the explicit
form `:Box<Int32>(args)` (similar to `:vector<Int32>(...)` for native templates):

```trust
b : Box<Int32> := Box();          # → c_Box<int32_t> c_b = c_Box<int32_t>();
b  = Box(7);                      # → c_b = c_Box<int32_t>(7);
c : Box<Int32> := :Box<Int32>(5); # → c_Box<int32_t> c_c = c_Box<int32_t>(5);

v := :vector<Int32>(1, 2, 3);     # → std::vector<int32_t> c_v = std::vector<int32_t>{1, 2, 3};
```

## Restrictions of the `::=` operator

A non-type in the RHS of `::=` (`func(...) ::= { }`, `name ::= "123"`, `term ::= term2(arg)`) is an error: `::=`
creates a type, it has no arithmetic/expressions. The "class-with-body" form (`func(arg) ::= Class(){...}`)
is not implemented in the current version (planned).

## Sets of allowed types {#type-sets}

> **Implemented:** declaring a set (`Name ::= :A + :B`) creates a type of its own — sets are interned by
> composition (a named set and the equivalent inline set yield the same type; **branch order does not affect
> identity**: `:Int8 + :Int16` == `:Int16 + :Int8`), and the declaration name is available as a type name. A set
> in a parameter (free function or **method**) is expanded into a hidden type parameter with that bound
> (`f(x:combi)` ≡ `<T:combi> f(x:T)`), and the call is resolved by membership (in C++ — one constrained
> template). A set in a **return** position is a value type (a closed `std::variant`); if it MATCHES a parameter
> set, it is the hidden parameter `T` itself (**positional matching**). Composite (template) set members are
> allowed. Details and restrictions — see [Functions](funcs/#type-sets).

## What is not implemented

Typical value parameters (`array<Int32, 4>`) and the model of a generalized "dispatcher function" are under
development. The concept is described in the [blog article](/en/blog/comparison/generics/), the current
implementation boundaries — in [Implementation status](../status/).

**Bounds on the type parameters** of generic functions (`<T:Integer> idk(x: T): T`) are supported. A bound
defines the **admissible set** of types for the parameter, so bounding is **not only narrowing**: inside the
bound expression `+` **widens** the set (union) and `-` **narrows** it (exclusion), while a concrete argument
is checked for **membership** in the set (`X ∈ Bound`; for a single-branch bound this reduces to the upper
bound `X <: Root`). The bound is part of the parameter's identity (`<T:Integer>` and `<T>` are different types),
and its violation produces a dedicated diagnostic. Bounds on the type parameters of a **type declaration**
(`<T:Integer> Box ::= ...`) still produce the explicit diagnostic “bounds on template parameters of a type
declaration are not implemented yet”.

The bound **link** defines the kind of predicate:

- `<T:Base>` — nominal: `T <: Base` (subtype in the type lattice; numeric chains such as `:Integer` work the
  same way).
- `<T ~ :Base>` — a **synonym** of `<T:Base>`: the same inheritance/subtype predicate and the same parameter
  identity (there is no second mechanism); an explicit "inherits" spelling that matches the expression operator.
- `<T <~ :View>` — **interface** (duck typing): `T` has all PUBLIC **METHODS** of the pattern `View`
  (name + a compatible signature). Fields are NOT transferred by a class pattern: an interface is behavior;
  field requirements are expressed by a LITERAL pattern `~~ ( n: Int32, )` (see [Operators](../operators/operators/)),
  where the member kind is explicit (`name` — a field, `name: Type` — a field with a type). A pattern without
  public methods cannot be a bound — an explicit error (a vacuous bound would grant member access without a
  requirement). In the body `T` *sees* the pattern's methods (`x.v()`), and C++ re-checks their presence at
  instantiation.
- `<T ~~ ( n: Int32, )>` — **structural over FIELDS**: the requirements are given by a LITERAL pattern
  (methods — by a class pattern). The required field is available in the body (`x.n`); C++ gets
  `requires(T p) { { p.n } -> std::convertible_to<...>; }`. A field without a type (`n`) is a presence-only
  requirement, but `x.n` cannot be typed through it (use `n: Type`). An empty pattern bound (`(,)`) is not
  allowed — a vacuous bound would grant member access without a requirement.

Branches can be combined — `<T:(<~:View + :Int32 - :Int8)>`: membership is checked per branch (one is enough),
exclusions apply inside their own branch. Head types must be incomparable only among **nominal** branches
(a structural branch forms no chain). If the bound has more than one branch, there is no single member source,
so accessing members through such a bound produces an explicit error
(“cannot access members through a union bound”). `~~~` (strict identity) is not allowed in bounds: as a
parameter constraint it degenerates the parameter itself (it stays in expressions).

**Named (duck) interface.** A set with a SINGLE structural branch is an interface:

```trust
:IView ::= :Class{ f(): Int32 := { @return 7; }; };   # requirement pattern
ICount ::= <~:IView;                                  # interface: “has the public member f”
use(x: ICount): Int32 := { @return x.f(); };            # ≡ <T <~ :IView> use(x: T): Int32
```

In a parameter position the interface is desugared into a hidden type parameter with that bound (the same
mechanism as for a numeric set), so a call is checked by membership with a diagnostic naming the missing
member, members are available through the pattern, and C++ receives `requires(...)`. In a **value** position
(a variable, a field, a return type) an interface is not allowed — an explicit diagnostic: storing an
interface-typed value requires type erasure and a method table (a separate capability).

**Second check in C++.** Wherever the constraint is **expressible**, codegen emits a C++20 constraint derived
from the SAME bound (a projection of the fact, not a second rule): a nominal class/record bound →
`requires std::derived_from<T, Base>`; a structural bound → `requires(T p) { { p.x } -> std::convertible_to<...>;
{ p.v() } -> std::convertible_to<...>; }`; a union of branches → a disjunction, exclusions → `&& !(...)`.
Numeric chains are projected into a **wide** C++ concept chosen by the type group (`typeGroupOf` owns the
grouping): `<T:Integer>` → `std::integral<T>`, `<T:Float…>` → `std::floating_point<T>`, `Bool`/`Char` →
`std::same_as`. The exact subtype closure is NOT enumerated: some builtin types may lack an available C++
implementation, and a disjunction would then be **narrower** than the contract (false rejections). The
rule of the generator is to **never narrow** the contract: the C++ constraint may be weaker than trust (set
exclusions are not subtracted in a wide concept), but a trust-accepted type is never rejected by C++.
Therefore a divergence “trust accepted / C++ failed to compile” means a bug on one of the two sides.

