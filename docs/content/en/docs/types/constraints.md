---
title: Type operations
weight: 7
tags: [types, generics, operators]
---

To work with types as values, various **type check and cast operators** are used.
They are also used to **describe type constraints** (bounds) in generic programming.
All type operators use the tilde **`~`** symbol in one way or another.

## Type comparison operators {#comparison}

Type comparison operators return the logical value `Bool()`.
The subject of comparison sets the **family** of operators, the strength — the number of tildes.

| Operator | Subject | Meaning |
|---|---|---|
| `~` | inheritance | the left operand type matches the right one **or is its descendant** |
| `~~` | field set | the left operand has **all** fields of the pattern (extra fields allowed) |
| `~~~` | exact field set | the left operand has **exactly** these fields (no extras, exact data types) |
| `<~` | interface | the left operand has **all** public methods of the pattern (extra methods allowed) |
| `<~~` | exact interface | the left operand has **exactly** these methods (exact signatures only) |

The left operand is a value of the checked type.

The right operand is a pattern, a type name (`:Class`) or a dictionary-set of fields (`(field1=_, field2=0,)`;
an empty one — `(,)`) for `~~`/`~~~` (data comparison operators also accept a type name — then the requirements are taken from
its fields). When comparing fields in a pattern dictionary only the field NAME is significant.


```trust
dog ~ :Animal;              # type dog — Animal or its descendant (inheritance)
:Dog ~ :Animal;             # Dog — a descendant of Animal (compile-time check)
:Animal ~ :Dog;             # false (the reverse relation — by swapping operands)
d ~~ (field1=_,);           # d has the field field1
d ~~~ (field1=_, field2=0,);# exactly these fields
d <~ :IView;                # d has all public methods of IView
d <~~ :IView;               # exactly the methods of IView (exact signatures)
```

`~~`/`~~~` declare requirements on FIELDS: `( n, )` — the field "exists" (presence only), `( n: Int32, )` — a field of
EXACT type; `~~~` additionally requires exactly this set of fields.
`<~`/`<~~` (interface) work with a **pattern class** and check its PUBLIC METHODS: fields are not part of the interface — they are expressed
by field operators.

An empty pattern is **allowed** (a type may have no public fields/methods):
non-strict operators `~~`/`<~` are true on an empty pattern (no requirements), strict `~~~`/`<~~` — true when
the checked pattern has no members.

**Keyword forms (DSL, without `@`).** The same operations correspond to keywords: `is`(`~`), `has`(`~~`),
`has_only`(`~~~`), `implements`(`<~`), `implements_only`(`<~~`); for casts — `as`(`~>`), `as?`(`~>?`),
`as_exact`(`~~>`), `as_exact?`(`~~?`). Examples: `d is :Base`, `d has (f=_,)`, `d implements :IView`,
`d as :Base`, `d as? :Base`, `d as_exact :Dog`.

### Static and dynamic checking {#dynamic-check}

- **Static (the main path):** if the type of the left operand is inferred at compile time, the result is folded
  into the constant `true`/`false` (inheritance — via the type registry). Zero cost in the generated code.
- **Dynamic:** `~~`/`~~~` have no dynamic form. `<~`/`<~~` on a polymorphic/erased type are checked at
  run time via the method/witness table (generated for nominal trust types and `:Any`); for
  native/unsupported types — an explicit error. `~` on a polymorphic/native C++ type is checked at run time
  (`dynamic_cast`, subtypes; for a `ptr` operand — a null-safe pointer check, for `shared` —
  `dynamic_pointer_cast`), and on erased `Any` — by `typeid` for a builtin target without subtypes or by the
  runtime descriptor of a nominal target (subtype). A native/class-like target in `Any ~` without a runtime descriptor is
  **an explicit error**, not `false`. The same check plan is used in expressions and in `match`.
- **On a `std::variant` value:** for set values (set as a value type) —
  `std::holds_alternative<T>`, for a `:Variant` value-variant — comparing the active alternative index
  (`std::variant::index`) — without RTTI and overhead. **On a `:Any` value** the carrier remembers the trust type
  of the assigned value, and `~` checks exactly it: numbers — by width (`Int8` fits `:Int32`, but not
  the other way round), nominals — by subtype; C++ `typeid` is not used. If the trust type of the value is not fixed
  (the value came from runtime/external code), the check goes by the dynamic C++ type.
- Execution is accompanied by the switchable warning `-Wdynamic-type-check` (`=ignore|warning|error`).
  `-fno-runtime-type-info` forbids dynamic `~` (and a dynamic interface using `typeid`);
  `-fno-method-tables` — dynamic `<~`/`<~~`. A type name from a string **variable** is opt-in
  `-freflection` (name-index descriptors, canonical namespace-qualified name); without the flag — an explicit
  compilation error.

## Type casts {#casts}

A type cast is a separate set of operators that likewise use the tilde.

A cast is an action (it returns a value of type `T`). The "strictness" logic of an operator matches the other operators.
`~>` — another, but related type is allowed (inheritance), `~~>` — only exact type equality.
A question mark after the operators (`~>?`, `~~>?`) is the safe form: it returns `std::optional<T>`.

`x ~> :T` — a nominal cast (static or dynamic) — converts the value `x` to the type `T`.
A statically provable case is equivalent to `static_cast<T>(x)`. Forced checking at compile time —
the `@[ comptime @]` attribute.

`x ~~> :T` — a **exact** dynamic cast: converts to `T` only if the dynamic type of `x` is **strictly** `T` (an analogue of `typeid(x) == typeid(T)`).

If the type is not inferable at compile time, a runtime check `dynamic_cast<T>(x)` is generated.
If the types are unrelated by inheritance, it is a compilation error. If the class hierarchy is unavailable to the compiler
(for example, not imported for native classes), then for the runtime check a switchable warning `-Wunproven-downcast` is issued
with a recommendation to declare/import the parents (for a native class — add its base classes to the `::-` import).

```trust
:Animal ::= :Class{ age:Int32 := _; };
:Dog ::= :Animal{ breed:Int32 := _; };
up(x:Dog):Animal := { return x ~> :Animal; };   # static_cast (proven)
a:Any := 5;
n := a ~> :Int32;                              # runtime check + getAs; failure -> Error
```

```trust
d := Derived();
q := d ~~> :Derived;                    # identity → Derived (static_cast)
p : @[reftype("ptr")@] Base := ...;     # pointer to the base
b := p ~~> :Derived;                    # typeid-identity → Derived* (failure → original)
a:Any := Derived();
o : std::optional<Derived> := a ~~>? :Derived;   # Optional on EXACT match
```

## Type constraints (bounds) {#bounds}

A bound sets the **admissible set** of types of a type parameter. It applies to type parameters of:

- generic functions, generic methods, generic operators and generic lambdas (`<T:Base>`);
- type declarations: template classes, native template interfaces (`<T:Base> Box ::= ...`).

A bound is part of the parameter identity (`<T:Integer>` and `<T>` are different types).
A bound is a set of types that is **extended** with `+` or **narrowed** with `-` (exclusion), and a concrete argument is checked for **membership**.

### Kinds of type constraints {#predicates}

| Notation | Constraint kind | Meaning |
|---|---|---|
| `<T:Base>` | nominal | `T < :Base` — only if there is an automatic conversion (for example, for integers) |
| `<T ~ :Base>` | nominal | **similar** to `<T:Base>`: a subtype is allowed taking the inheritance hierarchy into account |
| `<T <~ :IView>` | interface (METHODS) | duck typing: `T` has all PUBLIC **METHODS** of the pattern `IView` (name + compatible signature) |
| `<T ~~ ( n: Int32, )>` | structural (FIELDS) | requirements on fields from a LITERAL pattern: `( n, )` — the field exists, `( n: Type, )` — a field of exact type |

`~~~` (strict identity) is **not allowed** in bounds: as a parameter constraint it degenerates the parameter itself (it remains in expressions).

### Unions, exclusions and conjunctions {#composition}

- **Union/exclusion:** type branches are unioned with `+`, exclusions `-` act only within their own branch.
  `<T: + :Int32 - :Int8>`. Membership is checked over the branches (one is enough).
- **Interface groups (AND):** `<T <~ (:A, :B)>` — `T` must provide ALL patterns of the group (a comma = AND);
  available for the bindings `~`, `<~`, `<~~`; member order does not affect identity. For `~~` a group is not
  applicable: field grouping is expressed by ONE pattern list `~~ (a: Int32, b: Bool, )`.
- **C++ projection** — when generating C++ code the nominal bound of a class/record may be fixed in C++ code,
  for example `requires std::derived_from<T, Base>` or `requires(T p) { { p.x } -> std::convertible_to<...>; ... }`.
  Several types → a concept by group (`:Integer` → `std::integral<T>`, Float → `std::floating_point<T>`, `Bool`/`Char` → `std::same_as`) and so on.

```trust
:IComparable2 ::= :Class{ _lt_(a: @[reftype("ref")@] $, b: @[reftype("ref")@] $): Bool := ...; };
:IHashable   ::= :Class{ hash(): UInt64 := ...; };

<K <~ (:IComparable2, :IHashable)> pick(x: K): Int32 := { return 1; };  # K must support BOTH comparison AND hashing
```
