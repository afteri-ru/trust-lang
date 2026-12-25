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

Type check operators return `Bool()`: `~` (nominal inheritance), `~~` / `~~~` (fields), `<~` / `<~~`
(interface, public methods). The full table, prototype rules, static/dynamic checking and keyword forms
(`is`/`has`/`has_only`/`implements`/`implements_only`) are in
[Type constraints](../types/constraints/#comparison) (single source of truth).

```python
dog ~ :Animal;       # Animal or a descendant
:Animal ~ :Dog;      # false (the reverse relation — swap the operands)
d ~~ (field1=_,);    # d has a field field1
```

## Dynamic cast `~>` {#cast}

`x ~> :T` is a dynamic (nominal) cast: a statically proven upcast/identity is elided to `static_cast`,
downcast and `:Any` use a runtime check; failure — the `Error` outcome; the safe form `x ~>? :T` returns
`Optional<T>`. Reference kinds, pointee const, `-Wshared-value-cast`/`-Wunproven-downcast` and the ban on
`:T(x)` for `:Any`→class — in [Type constraints](../types/constraints/#cast).

```trust
up(x:Dog):Animal := { return x ~> :Animal; };   # static_cast (proven)
a:Any := 5;
n := a ~> :Int32;                              # runtime check + getAs; failure -> Error
```

## Exact cast `~~>` {#cast-exact}

`x ~~>` converts to `T` only on an **exact** match of the dynamic type (not a descendant); `~~>?` is the safe
form (`Optional<T>`). Identity — statically, downcast via `ptr`/ref — `typeid`-identity, `:Any` — exact trust
tag; full rules — [Type constraints](../types/constraints/#cast-exact).

```trust
d := Derived();
q := d ~~> :Derived;                    # identity → Derived (static_cast)
b := p ~~> :Derived;                    # typeid-identity → Derived* (failure → outcome)
```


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
