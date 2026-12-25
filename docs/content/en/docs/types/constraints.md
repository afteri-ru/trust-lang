---
title: Type constraints
weight: 7
tags: [types, generics, operators]
---

Single source of truth for working with types as values: **type comparison and cast operators** and the
**principles of describing type constraints** (bounds). Pages about variables, functions, classes, templates
and `match` link here instead of repeating these rules: constraints apply to type parameters of functions,
methods, operators, lambdas and type declarations (template classes, native templates), while check
operators apply in expressions and `match` branches.

## Type comparison {#comparison}

The check operators return `Bool()`. The **family** sets the subject, the number of tildes sets the
strength; nominal inheritance has its own operator:

| Operator | Subject | Meaning |
|---|---|---|
| `~` | nominal | the left operand type matches the right one **or is its descendant** (inheritance) |
| `~~` | fields | the left operand has **all** fields of the prototype (extra fields are allowed) |
| `~~~` | fields | the left operand has **exactly** these fields (no extra ones; field types are exact) |
| `<~` | interface | the left operand has **all** public methods of the prototype (extra methods are allowed) |
| `<~~` | interface | the left operand has **exactly** these methods (exact signatures) |

The right operand is a type name (`:Class`) for `~`/`<~`/`<~~` and a field prototype dictionary
(`(field1=_, field2=0,)`; empty — `(,)`) for `~~`/`~~~` (field operators also accept a type name — then the
requirements are taken from its fields). Only the field NAME matters in a prototype (the value after `=`,
including `_`, is not checked); an element with no extractable name (spread `...`, nested prototype) is an
error, not a silent skip. The left operand is a value (its type is checked) or a type name
(`:Dog ~ :Animal`).

```python
dog ~ :Animal;              # type of dog is Animal or its descendant (inheritance)
:Dog ~ :Animal;             # Dog is a descendant of Animal (compile-time check)
:Animal ~ :Dog;             # false (the reverse relation — swap the operands)
d ~~ (field1=_,);           # d has a field field1
d ~~~ (field1=_, field2=0,);# exactly these fields
d <~ :IView;                # d has all public methods of IView
d <~~ :IView;               # exactly the methods of IView (exact signatures)
```

`~~`/`~~~` declare FIELD requirements: `( n, )` — the field "exists" (presence only), `( n: Int32, )` — a field
with an EXACT type; `~~~` additionally requires exactly this field set. The member kind is strict: a field is
not satisfied by a same-named method, and vice versa (the diagnostic names the kind). `<~`/`<~~` (interface)
work with a **prototype class** and check its PUBLIC METHODS: fields are not part of an interface — they are
expressed by field operators. An empty prototype is **allowed** (a type may have no public fields/methods):
non-strict `~~`/`<~` with an empty prototype are true (no requirements), strict `~~~`/`<~~` — true when there
are exactly no members. A non-empty literal prototype on `~`/`<~`/`<~~` is an error; an empty `(,)` is allowed
for `~~`/`~~~`/`<~`/`<~~` (but not for nominal `~`).

`~~`/`~~~` are **compile-time only**: if the static type of the LHS is polymorphic, erased (`Any`/dictionary
element) or not deduced, a compile error is issued; there is no runtime field check. `<~`/`<~~` are checked
statically via `MethodTable`; the dynamic (polymorphic/erased type) form requires a runtime method table and is
otherwise a compile error. These operators have no negations — the `Bool()` result is checked as usual: the
`else` branch in `if`/`match` or comparison with `false`.

**Keyword forms (DSL, no `@`).** The same operations are available as keywords: `is`(`~`), `has`(`~~`),
`has_only`(`~~~`), `implements`(`<~`), `implements_only`(`<~~`); for casts — `as`(`~>`), `as?`(`~>?`),
`as_exact`(`~~>`), `as_exact?`(`~~>?`). Examples: `d is :Base`, `d has (f=_,)`, `d implements :IView`,
`d as :Base`, `d as? :Base`, `d as_exact :Dog`.

### Static and dynamic checking {#dynamic-check}

- **Static (the main path):** if the left operand type is deduced at compile time, the result is folded into a
  `true`/`false` constant (inheritance — via the type registry). Zero cost in the generated code.
- **Dynamic:** `~~`/`~~~` have no dynamic form. `<~`/`<~~` on a polymorphic/erased type are checked at runtime
  via a method/witness table (generated for nominal trust types and `:Any`); for native/unsupported types — an
  explicit error. `~` on a polymorphic/native C++ type is checked at runtime (`dynamic_cast`, subtypes; for a
  `ptr` operand — null-safe pointer check, for `shared` — `dynamic_pointer_cast`), and on an erased `Any` — by
  `typeid` for a builtin target without subtypes or by a runtime descriptor of the nominal target (subtype). A
  native/class-like target in `Any ~` without a runtime descriptor is an **explicit error**, not `false`. The
  same check plan is used in expressions and in `match`.
- **On a `std::variant` value:** for set values (see [A set as a value type](#type-set-value)) —
  `std::holds_alternative<T>`; for a `:Variant` value — comparing the active alternative index
  (`std::variant::index`) — no RTTI and no overhead. **On an `:Any` value** the carrier remembers the trust
  type of the assigned value, and `~` checks exactly that: numbers — by width (`Int8` fits `:Int32`, but not
  vice versa), nominals — by subtype; C++ `typeid` is not used. If the trust type of the value is not fixed
  (the value came from runtime/foreign code), the check uses the dynamic C++ type.
- Execution is accompanied by the disableable warning `-Wdynamic-type-check` (`=ignore|warning|error`).
  `-fno-runtime-type-info` forbids dynamic `~` (and dynamic interface using `typeid`); `-fno-method-tables` —
  dynamic `<~`/`<~~`. A type name from a string **variable** is opt-in `-freflection` (name-index of
  descriptors, canonical namespace-qualified name); without the flag — an explicit compile error.

## Type casts {#casts}

A cast is an action (returns a value of type `T`), not a `Bool()` predicate. The strict form of a cast in the
same family: `~>` — by subtype (inheritance), `~~>` — by exact equality of the dynamic type. With `?`
(`~>?`, `~~>?`) — the safe form: returns `Optional<T>` (a value or empty `_`), without an exception.

### Dynamic cast `~>` {#cast}

`x ~> :T` — a dynamic (nominal) cast: converts the value to type `T` by the inheritance relation.

- **Statically provable case** (upcast/identity: the static type of `x` is `T` or its subtype): the check is
  elided, `static_cast` is generated (zero cost). The result reference kind is preserved by covariant kinds
  (`ptr`/`shared`/`weak` — in the unchecked form); for other sources (value / native reference) the result is
  a VALUE `T`. A statically proven `~>?` always yields a non-empty `Optional<T>`.
- **Downcast** (the static type of `x` is a base, `T` is its descendant): `dynamic_cast` is generated — a
  runtime check (`b: Base&; b ~> :Derived` yields a value `Derived()`; `p: ptr Base; p ~> :Derived` —
  `Derived*`); on failure — the `Error` outcome for `~>` and empty `_` for `~>?`.
- Source — `:Any`: a runtime subtype check by trust tag (`anyTypeMatches`) and typed extraction (`getAs`); on
  failure — the `Error` outcome.
- **`(*s) ~> :T` copies the value, it does not cast the handle.** If `s: shared<Base>` (or `weak`/`unique`),
  `(*s) ~> :T` dereferences and casts the pointee VALUE: mutations are lost and the upcast copy slices the
  dynamic type. This pattern is accompanied by the warning `-Wshared-value-cast` (`=ignore|warning|error`); the
  right recipe is to cast the handle itself: `s ~> :Der` (the control block and dynamic type are preserved).
- **The pointee const of the source is preserved:** `shared<const Base> ~> :Der` yields `shared<const Der>` (and
  `ptr<const Base> ~> :Der` — `ptr<const Der>`); removing const is forbidden (`reference pointee mismatch`).
- **Unrelated types.** A source not related to `T` by inheritance (neither upcast nor downcast) and not `:Any`:
  if the hierarchy is **closed** (both types are trust types declared in `.src`), this is a compile error; if the
  hierarchy is **not visible** to the compiler — a native `::-` import or a not yet resolved type parameter
  (`CRTP`) — a runtime check (`dynamic_cast`) is generated and the disableable warning `-Wunproven-downcast`
  (`=ignore|warning|error`) is issued with a recommendation to declare/import the parents (for a native class —
  add its base classes to the `::-` import). With a known hierarchy there is no warning.
- **`:T(...)` for `:Any`→class is forbidden.** Converting an erased `:Any` value to a class/record type via
  `:T(x)` is a nominal cast; use `~> :T` (dynamic) or `~>? :T` (safe). Numeric/string conversions and
  construction from a dictionary (`:T(dict)`) are not affected by this rule.

```trust
:Animal ::= :Class{ age:Int32 := _; };
:Dog ::= :Animal{ breed:Int32 := _; };
up(x:Dog):Animal := { return x ~> :Animal; };   # static_cast (proven)
a:Any := 5;
n := a ~> :Int32;                              # runtime check + getAs; failure -> Error
```

### Exact cast `~~>` {#cast-exact}

`x ~~> :T` is an **exact** dynamic cast: it converts to `T` only if the dynamic type of `x` is **exactly** `T`
(not a descendant); analogous to `typeid(x) == typeid(T)`.

- **Identity** (the static type of `x` is exactly `T`): statically, `static_cast` is generated.
- **Downcast is possible** (`ptr`/reference to a base, `T` is a descendant): a runtime `typeid`-identity check
  (`typeid(x) == typeid(T)`); the result is `T*` for a `ptr` source, otherwise a VALUE `T` (a copy).
- `:Any` source: a runtime check of the **exact** trust tag (`anyTypeMatchesExactly`).
- On failure — the `Error` outcome (`~~>`) or empty `_` (`~~>?`).
- Upcast-only (the target is the source base), unrelated types and a by-value source in a downcast are a
  **compile error** (exact dynamic type match is impossible).
- It is **not part of `match`**: a cast is an action (a value), while `match` operators are `Bool()` predicates;
  it is available as an ordinary expression in the body of a `case` branch.

```trust
d := Derived();
q := d ~~> :Derived;                    # identity → Derived (static_cast)
p : @[reftype("ptr")@] Base := ...;     # pointer to a base
b := p ~~> :Derived;                    # typeid-identity → Derived* (failure → outcome)
a:Any := Derived();
o : Optional<Derived> := a ~~>? :Derived;   # Optional on EXACT match
```

## Type constraints (bounds) {#bounds}

A bound sets the **allowed set** of types of a type parameter. It applies to type parameters of:

- generic functions, generic methods, generic operators and generic lambdas (`<T:Base>`);
- type declarations: template classes, native template interfaces (`<T:Base> Box ::= ...`).

The bound is part of the parameter identity (`<T:Integer>` and `<T>` are different types), and its violation
gives a dedicated diagnostic (`argument does not satisfy the bound ...`). A bound is a set, so `+` **widens**
the set (union), `-` **narrows** it (exclusion), and a concrete argument is checked for **membership** in the
set (`X ∈ Bound`; for a single-branch bound this is the upper bound `X <: Root`).

Inside a template body a type parameter with a single-branch class bound *sees* its members: fields, methods,
`[]` and declared operators are looked up from the head type of the bound, while the static type of the value
remains the parameter. With a union of branches or a conjunction group there is no single source of members —
member access through such a bound gives an explicit error ("cannot access members through a bound …; a single
branch without a union or conjunction group is required").

**Value parameter vs bound.** In a binder `<N:...>` the distinction is by annotation: a FUNDAMENTAL builtin
scalar (`Int32`/`Bool`/`Char`, ...) ⇒ a value parameter (`template <int32_t N>`, explicit argument `:f<5>`);
an alias (`:Integer`/`:Byte`/`:Double`, desugared to a scalar), a type set or a class (`:MyBase`) ⇒ a type
parameter with a bound.

### Kinds of predicates {#predicates}

| Form | Predicate kind | Meaning |
|---|---|---|
| `<T:Base>` | nominal | `T <: Base` — a subtype on the type lattice (numeric chains such as `:Integer` work the same way) |
| `<T ~ :Base>` | nominal | a **synonym** of `<T:Base>`: the same predicate and the same parameter identity |
| `<T <~ :View>` | interface (duck typing) | `T` has all PUBLIC **METHODS** of the prototype `View` (name + compatible signature); fields are not transferred |
| `<T ~~ ( n: Int32, )>` | structural by FIELDS | field requirements from a LITERAL prototype: `( n, )` — the field exists, `( n: Type, )` — a field with an exact type |

- The `<~` prototype is a class; without public methods it cannot be a bound (a vacuous bound would give
  member access without a requirement) — an explicit error. Inside the body `T` sees the prototype methods
  (`x.v()`); C++ re-checks method presence at instantiation.
- The `~~` prototype is literal only: a field without a type (`n`) gives an existence requirement, but access
  `x.n` via it is impossible (need `n: Type`). An empty bound prototype `(,)` is not allowed.
- `~~~` (strict identity) is **not allowed** in bounds: as a parameter constraint it degenerates the parameter
  itself (it remains in expressions).

### Unions, exclusions and conjunctions {#composition}

- **Union/exclusion:** branches are combined with `+`, exclusions with `-` act within their own branch:
  `<T:(<~:View + :Int32 - :Int8)>`. Membership is checked per branch (one is enough). Incomparability of head
  types is required only among **nominal** branches (a structural branch does not form a chain).
- **Conjunction group (AND):** `<T <~ (:A, :B)>` — `T` must provide ALL prototypes of the group (comma = AND);
  available for `~`, `<~`, `<~~`; the member order does not affect identity. For `~~` the group is not applied:
  AND of fields is expressed by ONE prototype list `~~ (a: Int32, b: Bool, )`, and more heterogeneous
  constraints — by checks in the template BODY.
- **C++ projection** (a check of the fact — not a second source of rules): a nominal class/record bound →
  `requires std::derived_from<T, Base>`; a structural one → `requires(T p) { { p.x } -> std::convertible_to<...>; ... }`;
  a union of branches → a disjunction, exclusions → `&& !(...)`; a conjunction → `A && B` (with the marker
  `/* trust-conjunction */`); numeric chains → a wide concept by type group (`:Integer` → `std::integral<T>`,
  Float → `std::floating_point<T>`, `Bool`/`Char` → `std::same_as`). The generator rule is to **never narrow**
  the contract: a type accepted by trust must not be rejected by C++.

```trust
:IComparable2 ::= :Class{ _lt_(a: @[reftype("ref")@] $, b: @[reftype("ref")@] $): Bool := ...; };
:IHashable   ::= :Class{ hash(): UInt64 := ...; };

<K <~ (:IComparable2, :IHashable)> pick(x: K): Int32 := { return 1; };  # K must provide BOTH comparison AND hash
```

### Type sets and named interfaces {#type-sets}

A type set is a **bound** language; it is declared as a named type or inline in a type position:

```trust
combi ::= :Int32 + :Float64;            # a named set (the name is available as a type name)
ICount ::= <~:IView;                    # a set with one structural branch — a named interface
sq(x:(:Int8 + :Float64)): Int32 := ...; # an inline set in a type position
```

- Sets are interned by composition: a named and an equivalent inline set give the same type; **branch order
  does not affect identity** (`:Int8 + :Int16` == `:Int16 + :Int8`). Head types of nominal branches must come
  from different (incomparable) chains; compound (template) members are allowed.
- **Parameter position** (of a free function or a method): the set is expanded into a hidden type parameter with
  this bound — `f(x:combi)` ≡ `<T:combi> f(x:T)` (in C++ one constrained template); a call is resolved by
  membership with a diagnostic naming the exact missing member; the same set in several parameters is one type
  parameter, two different sets in one signature are an error. A named interface (`ICount`) is expanded the
  same way (`C++ requires(...)`).
- **Value position** (variable/field/return): an interface is not allowed — an explicit diagnostic (storing an
  interface-type value requires type erasure and a method table). A set value is a closed `std::variant`
  ("exactly one of"), see below.

#### A set as a value type {#type-set-value}

- Each branch is an alternative; `match(x)` compares the variant index without RTTI. If the return composition
  MATCHES the parameter set, the return is the hidden type parameter `T` itself (positional matching).
- Changing the group of types in one variable is an error by default (`-Wwiden-variant`); widening to a closed
  variant is enabled explicitly (`-Wwiden-variant=warning`).
- Related record types (base and descendant) in one variable are not reduced to the base — an explicit
  annotation is required.

```python
x : (:Int32 + :StrChar) := 1;   # std::variant<int32_t, StrChar>
x = "s";                        # x.emplace<StrChar>("s")
match(x) ~ { case(:Int32) { ... }; case(:StrChar) { ... }; };
```

### Built-in interfaces {#builtin-interfaces}

The language core knows `:IComparable`/`:IEquatable` as system interfaces: the bound `<K <~ :IComparable>`
accepts a type if it provides an operator (`<`/`==`) — built-in (intrinsic) or declared (member/free). Container
keys are restricted this way: `map`/`set` and others → `:IComparable`, `unordered_*` → the conjunction
`(:IEquatable, :IHashable)` (the `:IHashable` interface with the method `hash(): UInt64` and `:IEquatable` are
declared in the loadable stdlib module `\stdcpp\key_constraints()`, not in the compiler; for built-in types
hashability is an intrinsic capability). The check is a single type-key relation "the type provides the
operation" (independent of the scope of the check site); in C++ each instantiation gets a `static_assert` with
the concrete type argument (a delegated check, not a source of truth).

See also: [Generic programming](generics/) (type-argument deduction, templates), [Functions](funcs/),
[Classes](class/), [Conditions and loops](../operators/flow/) (`match`).
