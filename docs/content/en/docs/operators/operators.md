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
| `+` / `+=` | addition |
| `-` / `-=` | subtraction |
| `*` / `*=` | multiplication (also applicable for repeating strings) |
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
checking](../types/numbers/): for signed machine integer arithmetic, an overflow raises `OutcomeMinus`.
Applying them to constants or non-numeric values is a compilation error.

> **Note:** `++` and `--` are two-character tokens, so an unspaced notation like `a--b` is recognized
> as `a--` and `b`. To subtract a negative number, separate the signs with a space: `a - -b`.

### Logical operators {#logical}

Logical operators apply **only to `Bool`**; there is no implicit truthiness conversion.
The result is `Bool`.

| Operator | Meaning | C++ |
|---|---|---|
| `!x` | logical negation | `!x` |
| `a && b` | logical AND (short-circuit) | `a && b` |
| `a \|\| b` | logical OR (short-circuit) | `a \|\| b` |

`!1` or `1 && true` is a compile-time error: the operand must be `Bool`.
There is no separate logical `XOR` operator: for `Bool` use `a != b`.

> **Precedence:** the grammar uses a flat, left-associative chain for logical and comparison
> operators. Use parentheses when mixing them: `(a < b) && (c < d)`. Do not rely on C++
> precedence rules.

### Bitwise operators {#bitwise}

The notations `.<.` (shift left), `.>>.` (shift right **by the sign of the type**: arithmetic for signed,
logical for unsigned), `.>.` (always logical/unsigned shift right), `.&.`, `.|.`, `.^.` (AND/OR/XOR)
are **binary** operators; `.~.` (NOT) is a **prefix** operator. All of them generate executable C++ code:
`.&.`→`&`, `.|.`→`|`, `.^.`→`^`, `.<.`→`<<`, `.>>.`→`>>` (for a signed type C++ `>>` is an arithmetic
shift, for an unsigned type it is a logical shift, which matches the "shift by the sign" rule), `.>.` —
a cast to the unsigned type of the same width followed by `>>`, `.~.`→`~`. In SMT verification of
contracts the same operators are translated into the BV operators
(`bvshl`/`bvashr`/`bvlshr`/`bvand`/`bvor`/`bvxor`/`bvnot`). Status — in the section
[Implementation status](../status/).

## Arithmetic comparison

The arithmetic comparison operators are the classic `<`, `>`, `<=`, `>=`, `==`, `!=`.
They are used to compare scalars and rational numbers; the equality operators `==` and `!=`
also allow comparing composite values.

## Value comparison

- `==` and `!=` — comparison with automatic casting of compatible types for any objects.
- `===` and `!==` — exact comparison for any objects (no automatic casting is performed);
  for objects, the placement addresses are compared.

## Type comparison

The check operators return `Bool`. The **family** determines the subject, the number of tildes — the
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

These operators have no negations — the `Bool` result is checked as usual: the `else` branch
in `if`/`match`, or a comparison with `false`.

### Static and dynamic checking

- **Static (the main path):** if the type of the left operand is inferred at compile time, the result
  is folded into the constant `true`/`false` (inheritance — by the type registry). Zero cost
  in the generated code.
- **Dynamic:** `~~`/`~~~` have no dynamic form. `<~`/`<~~` on a polymorphic/erased type are checked at
  runtime via a method/witness table (generated for nominal trust types and `:Any`); native/unsupported
  types are an explicit error. `~` on a polymorphic/native C++ type is checked at runtime
  (`dynamic_cast`, subtypes), while on an erased `Any` — by `typeid` for a builtin target without
  subtypes, or by the runtime descriptor of a nominal target (subtype). A native/class-like target in
  `Any ~` without a runtime descriptor is an **explicit error**, not `false`. The same check plan is
  used in expressions and in `match`. The runtime form emits a disableable warning
  `-Wdynamic-type-check` (`=ignore|warning|error`). `-fno-runtime-type-info` forbids dynamic `~`
  (and the dynamic interface check that uses `typeid`); `-fno-method-tables` forbids dynamic
  `<~`/`<~~`. A type name from a string **variable** is an opt-in `-freflection` feature (descriptor
  name-index with canonical namespace-qualified names); without the flag it is an explicit compilation
  error.
