---
title: Operators
tags: [operators, control-flow]
weight: 20
---

## Arithmetic operators {#arithmetic}

*TrustLang* arithmetic operators apply to [numeric types](../types/numbers/) and compound-assignment
forms. Every binary operator has a paired analogue `op=` that performs the operation and assigns
the result to the left operand (`a += 1;`):

| Operator | Action |
|---|---|
| `+` / `+=` | addition (for strings — concatenation) |
| `-` / `-=` | subtraction |
| `*` / `*=` | multiplication (for strings — repetition: `s * n`, `n * s`) |
| `/` / `/=` | division (the result is a floating-point number) |
| `//` / `//=` | integer division rounded down (as in Python) |
| `%` / `%=` | remainder of integer division |

There is no separate exponentiation operator (a power is computed by a function/repeated multiplication).
Rational arithmetic and `:BigInteger` are a separate strict branch: mixing with floating-point
numbers requires explicit conversion (see [Numbers and tensors](../types/numbers/)).

### Increment and decrement {#incdec}

The operators `++` (increment) and `--` (decrement) increase or decrease the target value by one.

| Form | Notation | Expression result |
|---|---|---|
| prefix | `++x`, `--x` | the **new** target value |
| postfix | `x++`, `x--` | the **old** target value |

```trust
  i := 0;
  a := i++;   # a == 0, i == 1  (postfix — old value)
  b := ++i;   # b == 2, i == 2  (prefix — new value)
  i--;        # i == 1
```

### Logical operators {#logical}

`&&` and `||` apply **only to `Bool()`** and there is no implicit conversion of a value to logical.

| Operator | Meaning | C++ |
|---|---|---|
| `!x` | logical negation (logical conversion to `Bool()`, then inversion) | `!x` |
| `a && b` | logical AND (short-circuit) | `a && b` |
| `a \|\| b` | logical OR (short-circuit) | `a \|\| b` |

`!x` is a **logical conversion to `Bool()`**: the operand is converted to a logical value and then inverted.
Forms: `Bool()` — the value itself; number/character — "non-zero" (`!0` — `true`, `!5` — `false`); string —
non-emptiness; `std::optional<T>` — presence of a value; `:Any` — runtime check; user type — a declared
conversion `Bool: Bool` (member, no parameters). The notation `!!x` gives the logical value itself (`Bool()`).

`1 && true` is a compilation error: the operands of `&&`/`||` must be `Bool()`.

**Comparison chains:** `a < b < c` expands into `a < b && b < c`, where the middle operand is evaluated **once**,
the comparison order is left to right, and the fast evaluation path is preserved.

### Bitwise operators {#bitwise}

The notations `.<.` (shift left), `.>>.` (shift right **by the type's sign**: arithmetic for signed types,
logical for unsigned ones), `.>.` (always a logical/unsigned right shift), `.&.`, `.|.`,
`.^.` (AND/OR/XOR) are **binary** operators; `.~.` (unary NOT) is **prefix**.

They all generate executable C++ code: `.&.`→`&`, `.|.`→`|`, `.^.`→`^`, `.<.`→`<<`, `.>>.`→`>>`
(for a signed type C++ `>>` gives an arithmetic shift, for an unsigned one a logical shift, which
matches the "shift by sign"), `.>.` — to an unsigned type of the same width followed by `>>`,
`.~.`→`~`.

Bitwise operators apply **only to integer** types (a floating-point operand is a
compilation error). Integer division `//`/`//=` also requires **integer** operands. Under
SMT verification of contracts the same operators are translated into BV operators
(`bvshl`/`bvashr`/`bvlshr`/`bvand`/`bvor`/`bvxor`/`bvnot`).

## Comparison operators {#comparison}

Arithmetic comparison operators are the classic `<`, `>`, `<=`, `>=`, `==`, `!=`.
They compare scalars and rational numbers; the equality operators `==` and `!=`
also allow comparing compound values.

The operators `==` and `!=` compare with *automatic conversion of compatible numeric types*.
Whereas the exact comparison operators `===` and `!==` first compare the exact type without automatic conversion,
to avoid implicit numeric conversions (`Int8 === Int32` is an error).

Type comparison operators are described in the [type system](/en/docs/types/constraints/).

## The `??` operator {#coalesce}

The default-value operator `a ?? b` returns the **value** of the left operand,
and if it is empty (`_`) — the value of the right operand.

```trust
x? : Int32 := 5;
y? : Int32 := _;
a := x ?? 0;      # 5 (x has a value)
b := y ?? 7;      # 7 (y is empty -> default value)
```

## Optional field access {#safe-nav}

The safe navigation operator for fields `?.` allows accessing a field **through `std::optional<T>`**.
If the object is empty (`_`), the result is empty too (`std::optional<field>`), without dereferencing,
otherwise — the field value wrapped in `std::optional<T>`:

The object is evaluated **exactly once**; it combines nicely with `??`:

```trust
:Point ::= :Class{ x: Int32 := _; };
p? : Point := :Point(3);
q? : Point := _;
a := p?.x ?? 0;     # 3 (p is not empty)
b := q?.x ?? 7;     # 7 (q is empty -> default value)
```
