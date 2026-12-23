---
title: Operators
tags: [operators, control-flow]
weight: 20
---

## Arithmetic operators

The arithmetic operators of *TrustLang* are applicable to [numeric types](../types/numbers/) and to assignment
forms. Each binary operator has a paired analog `op=`, which performs the operation and
assigns the result to the left operand (`a += 1;`):

| Operator | Action |
|---|---|
| `+` / `+=` | addition (for strings — concatenation) |
| `-` / `-=` | subtraction |
| `*` / `*=` | multiplication (for strings — repetition: `s * n`, `n * s`) |
| `/` / `/=` | division (the result is a floating-point number) |
| `//` / `//=` | integer division rounded toward the smaller value (as in Python) |
| `%` / `%=` | remainder of integer division |

There is no separate exponentiation operator (the power is computed by a function/repeated multiplication).
Arithmetic of rational numbers and `:BigInteger` is a separate strict branch: mixing with floating-point
numbers requires an explicit conversion (see [Numbers and tensors](../types/numbers/)).

### Increment and decrement {#incdec}

The `++` (increment) and `--` (decrement) operators increase or decrease the value of the target by one.
Both forms are supported:

| Form | Notation | Expression result |
|---|---|---|
| prefix | `++x`, `--x` | the **new** value of the target |
| postfix | `x++`, `x--` | the **old** value of the target |

```python
i := 0;
a := i++;   # a == 0, i == 1  (postfix — old value)
b := ++i;   # b == 2, i == 2  (prefix — new value)
i--;        # i == 1
```

The operand must be a modifiable lvalue of a numeric type (a variable, field or element). The operators
are equivalent to `x += 1` / `x -= 1` and are subject to the same [integer overflow
checking](../types/numbers/): for signed machine integer arithmetic, an overflow raises `Error`.
Applying them to constants or non-numeric values is a compilation error.

> **Note:** `++` and `--` are two-character tokens, so an unspaced notation like `a--b` is recognized
> as `a--` and `b`. To subtract a negative number, separate the signs with a space: `a - -b`.

### Logical operators {#logical}

`&&` and `||` apply **only to `Bool()`**; there is no implicit truthiness conversion. The result is `Bool()`.

| Operator | Meaning | C++ |
|---|---|---|
| `!x` | logical negation (logical conversion to `Bool()`, then inversion) | `!x` |
| `a && b` | logical AND (short-circuit) | `a && b` |
| `a \|\| b` | logical OR (short-circuit) | `a \|\| b` |

`!x` performs a **logical conversion to `Bool()`**: the operand is converted to its logical value, then inverted.
Forms: `Bool()` — the value itself; number/char — "not zero" (`!0` is `true`, `!5` is `false`); string —
non-emptiness; `Optional` — presence of a value; `:Any` — a runtime check; a user type — a declared
`Bool: Bool` conversion (member, no parameters). Writing `!!x` yields the logical value itself (`Bool()`).

`1 && true` is a compile-time error: `&&`/`||` operands must be `Bool()` (obtain one via `!!x`).
There is no separate logical `XOR` operator: for `Bool()` use `a != b`.

> **Comparison chains:** `a < b < c` unfolds into `a < b && b < c`; the middle operand is
> evaluated **once**, left-to-right, with short-circuit preserved (as in Python). Only arithmetic
> comparisons (`< > <= >= == !=`) are allowed; `===`/`!==`, member/interface checks
> (`~`/`~~`/`<~`/`<~~`) and casts are not part of a chain. A chain is not allowed in a loop
> condition (`while`/`do-while`) — the middle operand would be re-evaluated per iteration; store
> the comparison in a variable.
>
> **Precedence (as in C++/Python/Rust/Go):** lowest to highest — `..` (range) < `||` < `&&` <
> comparisons (`== != < > <= >=`, and `===`/`!==`, `~`/`~~`/`<~`/`<~~`, casts) <
> bitwise (`.&. .|. .^. .<. .>. .>>.`) < `+ -` < `* / // %`. A comparison binds **tighter** than
> `&&`/`||`, and `&&` tighter than `||`. So `a == b || c == d` = `(a == b) || (c == d)` — no
> parentheses needed.

### Bitwise operators {#bitwise}

The notations `.<.` (shift left), `.>>.` (shift right **by the sign of the type**: arithmetic for signed,
logical for unsigned), `.>.` (always logical/unsigned shift right), `.&.`, `.|.`, `.^.` (AND/OR/XOR)
are **binary** operators; `.~.` (NOT) is a **prefix** operator. All of them generate executable C++ code:
`.&.`→`&`, `.|.`→`|`, `.^.`→`^`, `.<.`→`<<`, `.>>.`→`>>` (for a signed type C++ `>>` is an arithmetic
shift, for an unsigned type it is a logical shift, which matches the "shift by the sign" rule), `.>.` —
a cast to the unsigned type of the same width followed by `>>`, `.~.`→`~`. Bitwise operators apply
**only to integer** types (a floating-point operand is a compile error). Integer division
`//`/`//=` also requires **integer** operands. In SMT verification of
contracts the same operators are translated into the BV operators
(`bvshl`/`bvashr`/`bvlshr`/`bvand`/`bvor`/`bvxor`/`bvnot`). Status — in the section
[Implementation status](../status/).

**C++ forms are not parsed.** The natural `&`/`|`/`^`/`<<`/`>>`/`~` and the compound `|=`/`&=`/`^=`
are **not** bitwise operators in TrustLang: `~` is the nominal type check (`x ~ :T`), `&` takes a
reference. When porting C++, the compiler generates a precise diagnostic and a fix-it: `a |= b` →
`a = a .|. b`, `a & b` → `a .&. b`, `~a` → `.~. a`. Syntax hints — `-Whelp-dsl`.

## Arithmetic comparison

The arithmetic comparison operators are the classic `<`, `>`, `<=`, `>=`, `==`, `!=`.
They are used to compare scalars and rational numbers; the equality operators `==` and `!=`
also allow comparing composite values.

## Value comparison

- `==` and `!=` — comparison with automatic casting of compatible numeric types for any objects.
- `===` and `!==` — **strict** comparison: both operands must have the **same canonical type**
  (no implicit numeric conversions; `Int8 === Int32` is a compile error). The result is `Bool()`.
  For user-defined types `===`/`!==` are ordinary overloadable operators (system names
  `_eqexact_`/`_neexact_`, member or free form); for built-in scalars the built-in C++
  comparison is used under the "same type" precondition. In `match`, `===` checks a value pattern
  with the same strict typing.

## Type comparison

The check operators return `Bool()`. The **family** determines the subject, the number of tildes — the
strength; nominal inheritance is a separate operator:

| Operator | Subject | Meaning |
|---|---|---|
| `~` | nominal | the type of the left operand matches the right one **or is its descendant** (inheritance) |
| `~~` | fields | the left operand has **all** fields of the pattern (extra fields are allowed) |
| `~~~` | fields | the left operand has **exactly** these fields (no extras; exact field types) |
| `<~` | interface | the left operand has **all** public methods of the sample (extra methods are allowed) |
| `<~~` | interface | the left operand has **exactly** these methods (exact signatures) |

The right operand is a type name (`:Class`) for `~`/`<~`/`<~~` and a field-pattern dictionary
(`(field1=_, field2=0,)`; empty — `(,)`) for `~~`/`~~~` (the field operators also accept a type name —
then the requirements are taken from its fields). Only the field NAME matters in a pattern (the
value after `=`, `_` included, is not checked); an element that yields no name (a `...` spread, a nested
pattern) is an error rather than a silent skip. The left operand is a value (its type is checked) or a
type name (`:Dog ~ :Animal`).

```python
dog ~ :Animal;              # type of dog is Animal or its descendant (inheritance)
:Dog ~ :Animal;             # Dog is a descendant of Animal (compile-time check)
:Animal ~ :Dog;             # false (the reverse relation — by swapping the operands)
d ~~ (field1=_,);           # d has the field field1
d ~~~ (field1=_, field2=0,);# exactly these fields
d <~ :IView;                # d has all public methods of IView
d <~~ :IView;               # exactly the methods of IView (exact signatures)
```

`~~`/`~~~` declare FIELD requirements: `( n, )` — a field “exists” (presence only),
`( n: Int32, )` — a field with an EXACT type; `~~~` additionally requires exactly this field set.
The member kind is strict: a field is not satisfied by a same-named method and vice versa (the
diagnostic names the kind). `<~`/`<~~` (interface) work with a **class sample** and check its PUBLIC
METHODS: fields are not part of an interface — they are expressed by the field operators. An empty
sample is **admissible** (a type may have no public fields/methods): the loose `~~`/`<~` are true for an
empty sample (no requirements), the strict `~~~`/`<~~` are true when there are exactly no members. A
non-empty literal on the right of `~`/`<~`/`<~~` is an error; the empty `(,)` is admissible for
`~~`/`~~~`/`<~`/`<~~` (but not for the nominal `~`).

`~~`/`~~~` are **compile-time only**: if the static type of the left operand is polymorphic, erased
(`Any`/a dictionary element), or not inferred, a compilation error is issued; there is no runtime
field check. `<~`/`<~~` are checked statically via `MethodTable`; the dynamic form (polymorphic/erased
type) requires a runtime method table and is a compilation error without it.

These operators have no negations — the `Bool()` result is checked as usual: the `else` branch
in `if`/`match`, or a comparison with `false`.

**Keyword forms (DSL, no `@`).** The same operations also have keywords: `is`(`~`), `has`(`~~`),
`has_only`(`~~~`), `implements`(`<~`), `implements_only`(`<~~`); for casts — `as`(`~>`),
`as?`(`~>?`), `as_exact`(`~~>`), `as_exact?`(`~~>?`). Examples: `d is :Base`, `d has (f=_,)`,
`d implements :IView`, `d as :Base`, `d as? :Base`, `d as_exact :Dog`.

### Static and dynamic checking

- **Static (the main path):** if the type of the left operand is inferred at compile time, the result
  is folded into the constant `true`/`false` (inheritance — by the type registry). Zero cost
  in the generated code.
- **Dynamic:** `~~`/`~~~` have no dynamic form. `<~`/`<~~` on a polymorphic/erased type are checked at
  runtime via a method/witness table (generated for nominal trust types and `:Any`); native/unsupported
  types are an explicit error. `~` on a polymorphic/native C++ type is checked at runtime
  (`dynamic_cast`, subtypes; for a `ptr` operand — a null-safe pointer check, for `shared` —
  `dynamic_pointer_cast`), while on an erased `Any` — by `typeid` for a builtin target without
  subtypes, or by the runtime descriptor of a nominal target (subtype). A native/class-like target in
  `Any ~` without a runtime descriptor is an **explicit error**, not `false`. The same check plan is
  used in expressions and in `match`. The runtime form generates a disableable warning
  `-Wdynamic-type-check` (`=ignore|warning|error`). `-fno-runtime-type-info` forbids dynamic `~`
  (and the dynamic interface check that uses `typeid`); `-fno-method-tables` forbids dynamic
  `<~`/`<~~`. A type name from a string **variable** is an opt-in `-freflection` feature (descriptor
  name-index with canonical namespace-qualified names); without the flag it is an explicit compilation
  error.

## Dynamic cast `~>` {#cast}

`x ~> :T` is a dynamic (nominal) cast: it converts a value to type `T` along the inheritance relation.
Unlike the `~` checks, it returns not `Bool()` but a value of type `T`.

- If the relation is **statically provable** (upcast/identity: the static type of `x` is `T` or its subtype),
  the check is elided and `static_cast` is generated (zero cost). The result keeps the reference kind for
  covariant kinds (`ptr`/`shared`/`weak` — unguarded form); for other sources (value / native reference)
  the result is the VALUE `T`.
- **Downcast** (the static type of `x` is a base and `T` is its descendant): `dynamic_cast` is generated — a
  runtime check (`b: Base&; b ~> :Derived` yields a `Derived()` value; `p: ptr Base; p ~> :Derived` — `Derived*`);
  on failure — the `Error` outcome for `~>` and the empty `_` for `~>?`.
- A source of `:Any`: a runtime subtype check against the trust tag (`anyTypeMatches`) followed by typed
  extraction (`getAs`); on failure — the `Error` outcome.
- **`(*s) ~> :T` copies the value instead of casting the handle.** If `s: shared<Base>` (or
  `weak`/`unique`), `(*s) ~> :T` dereferences and casts the pointee VALUE: mutations are lost and an
  upcast of the copy slices its dynamic type. Such a pattern is reported with the warning
  `-Wshared-value-cast` (`=ignore|warning|error`); the right recipe is to cast the handle itself:
  `s ~> :Der` (the control block and dynamic type are preserved).
- **The source pointee-const is preserved:** `shared<const Base> ~> :Der` yields `shared<const Der>`
  (and `ptr<const Base> ~> :Der` yields `ptr<const Der>`); dropping const is forbidden (`reference pointee mismatch`).
- A source unrelated to `T` by inheritance (neither upcast nor downcast) and not `:Any`. If the hierarchy
  is **closed** (both types are trust types declared in `.src`), it is a compile error. If the hierarchy is
  **not visible** to the compiler — a native `::-` import or a not-yet-resolved type parameter (`CRTP`) —
  a runtime check (`dynamic_cast`) is generated together with the suppressible warning
  `-Wunproven-downcast` (`=ignore|warning|error`) recommending that the parents be declared/imported (for a
  native class — add its base classes to the `::-` import). With a known hierarchy there is no warning.

> **`:T(...)` for `:Any`→class is forbidden.** Casting an erased `:Any` value to a class/record type
> via `:T(x)` is a nominal cast; use `~> :T` (dynamic) or `~>? :T` (safe). Numeric/string conversions
> and construction from a dictionary (`:T(dict)`) are not affected.

`x ~>? :T` is a safe cast: it returns `Optional<T>` — the value on success or the empty `_` on
failure (no exception). The statically proven case always yields a non-empty `Optional<T>`.

```trust
:Animal ::= :Class{ age:Int32 := _; };
:Dog ::= :Animal{ breed:Int32 := _; };
up(x:Dog):Animal := { return x ~> :Animal; };   # static_cast (proven)
a:Any := 5;
n := a ~> :Int32;                              # runtime check + getAs; failure -> Error
```

## Exact cast `~~>` {#cast-exact}

`x ~~> :T` is an **exact** dynamic cast: it converts to `T` only if the dynamic type of `x` is
**exactly** `T` (not a descendant). It is the strict form of the `~>` cast in the same family:
`~>` matches by subtype, `~~>` by equality (analogous to `typeid(x) == typeid(T)`, like `downcast`
in Rust and `x.(T)` for a concrete `T` in Go).

- **Identity** (static type of `x` is exactly `T`): resolved statically, generates `static_cast`.
- **Downcast is possible** (`ptr`/reference to a base, `T` is a descendant): runtime `typeid`-identity
  check (`typeid(x) == typeid(T)`); the result is `T*` for a `ptr` source, otherwise the VALUE `T`
  (a copy).
- Source `:Any`: runtime **exact** trust-tag check (`anyTypeMatchesExactly`).
- On failure — the `Error` outcome (`~~>`) or the empty `_` (`~~>?`).
- Upcast-only (target is a base of the source), unrelated types and a by-value source in a downcast
  are a **compile error** (an exact dynamic-type match is impossible).
- It is **not** a `match` operator: a cast is an action (a value), whereas `match` operators are
  `Bool()` predicates. It is available as an ordinary expression inside a `case` body.

```trust
d := Derived();
q := d ~~> :Derived;                    # identity -> Derived (static_cast)
p : @[reftype("ptr")@] Base := ...;     # pointer to a base
b := p ~~> :Derived;                    # typeid-identity -> Derived* (failure -> outcome)
a:Any := Derived();
o : Optional<Derived> := a ~~>? :Derived;   # Optional on an EXACT match
```

Keyword forms: `as_exact`(`~~>`), `as_exact?`(`~~>?`).

## Safe navigation `?.` {#safe-nav}

`obj?.field` accesses a field **through `Optional`**: if the object is empty (`_`), the result is
also empty (`Optional<field>`), with no dereference. Otherwise it is the field value wrapped in
`Optional`:

- The object must be an `Optional<Record>` (the `x? : Rec` form); the result is `Optional<field type>`.
- A non-Optional object is a compile error.
- The object is evaluated **exactly once**; it composes well with `??`:

```trust
:Point ::= :Class{ x: Int32 := _; };
p? : Point := :Point(3);
q? : Point := _;
a := p?.x ?? 0;     # 3 (p is present)
b := q?.x ?? 7;     # 7 (q is empty -> default value)
```

## Coalescing `??` {#coalesce}

`a ?? b` returns the **value** of the left operand; if it is empty (`_`), it returns the right
operand (the default value):

- The left operand must be an `Optional<T>` (the `x? : T` form); the result is a value of type `T`.
- The right operand is a value of the same type `T` (the default value).
- The left operand is evaluated **exactly once**.

```trust
x? : Int32 := 5;
y? : Int32 := _;
a := x ?? 0;      # 5 (x has a value)
b := y ?? 7;      # 7 (y is empty -> default value)
```

A non-`Optional` left operand is a compile error. Coalescing an `Optional` of a reference value
(`Optional<shared<T>>`) is **not supported** in the current version — an explicit error.

## Indexing `[]` and call ``

`[]` and `` are overloadable member operators of a type, declared with the system names `_getitem_`
and `_call_` (like the other operators; the correspondence table is in
[Classes and structs](../types/class/)).

- `a[i]` → `_getitem_` — a **variadic** operator (1..N indices, akin to C++23 multidimensional
  `operator[]`): `a[i]` — an element, `a[i, j]` — a multi-index. Built-in containers
  (`:Array`/`:Str`/`:Tensor`) use the SAME operator: bounds are checked by default, a negative index
  counts from the end, and a slice `a[i..j]` yields a non-owning view.
- `a(args)` → `_call_` — calling a value of the type (any number of arguments).
- `a []= v` → `_appenditem_` — **appending** (append, `push_back` semantics): built-in containers declare
  it as a binding (`:Vector` → `%push_back`, `:Str` → `%append`); `Dict` is special (a positional element
  as `Any` with an empty name; `a []= ... d2` → `extend`).
- `a[k] = v` → `_setitem_` — **assignment by subscript** (insert-on-write): a declared operator
  (`OrderedMap` → `%put`), WITHOUT returning a reference into internal storage. Containers whose
  `_getitem_` returns a reference (`:Array`/`:Str`) write through it (their own form) and need no `_setitem_`.

The form of the target C++ access is given by the implementation binding (`[]` → `obj[i]`,
`` → `obj(...)`, `[]=` → `obj.<member>(v)`, `[]:=` (write) → `obj.<member>(k, v)`).

## Overloadable member access `.`

`.` is an overloadable operator (the method `_dot_(name: StrChar): T`) that does not exist in C++.
The semantics is a **fallback**: a declared field/method with the same name takes priority; `_dot_` is
called only when the normal member lookup finds nothing. The member name is passed as a compile-time
string literal, and all checking and selection are done by the compiler (with no `_dot_` and no member
— a compile-time error, never reaching compiler). See
[Classes and structs](../types/class/#dot-operator) for details.



## Size and alignment (`sizeof`/`alignof`)

`sizeof` and `alignof` are built-in compile-time operations with the `:UInt64` result. The operand is a
type (`sizeof(:Int32)`, `sizeof(Int32)`, `alignof(:Int32)`) or an expression (`sizeof(expr)`); the
expression is not evaluated. Layout/size are delegated to the target C++ (layout is not part of the
language model), so the values are usable in `@[comptime@]` contexts where the target C++ allows it.
