---
title: Classes
weight: 5
tags: [types, oop, collections]
---

Records `:Struct` (strictly POD) and `:Class` (with inheritance) describe a composite type with named
fields and methods. The set of fields is fixed at compile time and can only be extended in descendants
(unlike a dictionary `:Dictionary`, see [Dictionaries and sets](dicts/)). Both types are generated as
C++ `struct` (members are public by default); `:Struct` is additionally checked for triviality (POD).
Enumerations, variants and tuples are described in [Dictionaries and sets](dicts/), template classes in
[Generic programming](generics/#class-template), native classes in [Native types](native/).

## Principal differences from C++

- **Declaration:** a type is `Name ::= :Class{ ... };`, a member is `:=` (`field:Type := value;`,
  `method(args):T := { ... };`); the body-less form with ellipsis (`Name ::= :Class ...;`) is a forward
  declaration (C++ incomplete type).
- **Visibility and inheritance** are set by standalone markers `::` (public), `_::` (protected),
  `__::` (private) instead of keywords; the default is `public`.
- **Virtuality** — attributes `@[virtual@]`, `@[override@]`, `@[final@]`; a const method — `^` /
  `@[const@]`, a mutable field — `@[mutable@]`.
- **Base initialisation:** there is no initialiser list — the base must have a default constructor (or
  default field values). Named arguments without a declared constructor mean aggregate initialisation
  (C++20 designated initialisers).
- **Extending a class from outside:** `Type:: { ... }` adds methods, `@[supersede@]` replaces a member —
  there is no C++ analogue.
- **Operators** are system names (`_eq_`, `` `==` ``, `_getitem_`, `` `[]` ``, ...); a symbol is
  syntactic sugar; `operator...` is generated only for operators that exist in C++.
- **Dot member access** is overloadable by the method `_dot_(name: StrChar)` (C++ has no `operator.`).
- **Slicing a polymorphic object** into a by-value variable of the base type is diagnosed (`-Wslicing`).
- **Ownership cycles** (`shared`/`value`) and a diamond of inheritance without `@[virtual@]` are compile errors.

## Declaration, fields and methods

```python
Point  ::= :Struct{ x:Int32 := _; y:Int32 := _; };                # POD: fields without a value
Animal ::= :Class{ name:Int32 := 0; speak():Int32 := { return 1; }; };
Dog    ::= :Animal{ age:Int32 := _; };                            # inheritance
Node   ::= :Class{ next : @[reftype("shared")@] Node := _; };      # self-reference is allowed
```

- `field:Type := _` — a field without a default value; `field:Type := value` — with a value.
  For `:Struct` a default value is **forbidden** (breaks POD), for `:Class` it is allowed.
- `member := ...` — a member declaration; a method prototype (no body) may be completed by a definition
  with the same signature later in the class body.
- `:Name ::= :Class;` without a body and without `...` is not a forward declaration: a forward
  declaration is only the `Name ::= :Class ...;` form; a repeated definition is an error.
- The type name is visible inside its own body (injected-class-name), so a self-reference needs no
  forward declaration; `shared`/`weak`/`unique` references to an incomplete type are allowed, a
  value field of the type itself is an infinite-size error.
- Static members are addressed as `Type::Name`; inside the type body — by the short name or `@::Name`.

### Nested types {#nested-types}

A leading `:` distinguishes a type declaration from a field/method (`:Type ::= ...;`). A nested type is
an actually nested C++ type: outside it is addressed `Class::Type`, inside the class body — by the
short name `Type`. Supported: `:Enum`, `:Variant`, a nested record/class and aliases
(`:Type ::= T;` — a new nominal type, `:Type ::- T;` — a second name). Enum/variant members are
`Class::Type.MEMBER` / `Class::Type.Alt`.

```python
Expression ::= :Class{
    :Type ::= (NONE=0, BOOLEAN=1,):Enum;   # address outside: Expression::Type
    kind:Type := Type.NONE;                # short name inside the body
};
k := Expression::Type.BOOLEAN;
```

## Inheritance {#inheritance-access}

The inheritance variant is set by a standalone marker in the base list — it applies to all subsequent
bases until the next marker:

| Marker | C++ |
|---|---|
| `::` | `public` |
| `_::` | `protected` |
| `__::` | `private` |

```python
:Base ::= :Class{ a:Int32 := _; };
:Other ::= :Class{ b:Int32 := _; };
:D ::= __::, :Base, ::, :Other{ };    # struct D : private Base, public Other
```

Any other namespace name in the marker position (`foo::`) is a compile error.

### Virtual inheritance {#virtual-inheritance}

The `@[virtual@]` attribute before a base enables virtual inheritance (one base sub-object for the whole
hierarchy, diamond inheritance without ambiguity):

```python
:Base ::= :Class{ v:Int32 := 7; };
:B ::= @[virtual@] :Base{ };
:C ::= @[virtual@] :Base{ };
:D ::= :B, :C{ };                      # one Base sub-object
```

If a base is reachable more than once via non-virtual paths — error. For a diamond every edge leading to
the base must be virtual; a direct repeat of a base in one list (`:A, :A`) is an error regardless of
`@[virtual@]`.

## Member visibility {#member-visibility}

The visibility of methods and fields is set by the same standalone markers `::` / `_::` / `__::`; a
marker is an ordinary body member (terminated by `;`), applies to all subsequent members, and the
default is `public`.

```python
Animal ::= :Class{
    name:Int32 := 1;                    # public (default)
    __::;                               # from here — private
    secret:Int32 := 2;
    _::;                                # from here — protected
    prot():Int32 := { return 3; };
};
```

Accessing a `private` member outside its class and a `protected` member outside the class and its
descendants is a compile error (not a deferred C++ error). Leading `_`/`__` in a member name does not
restrict access.

## Constructors and destructors

A constructor is a method named as the class, a destructor is `~Name`; both are translated into C++
constructor/destructor and called automatically.

```python
Res ::= :Class{
    id:Int32 := _;
    Res(i:Int32) := { id = i; };        # constructor
    ~Res := { };                        # destructor
};
```

- **Named and default arguments:** `Rec(.b=2, .a=1)` or `Rec(1)` (if `b` has a default value; a default
  may reference only previous parameters).
- **Aggregate initialisation:** `:Point(.y=2, .x=1)` without a declared constructor generates a C++20
  designated initialiser in field declaration order; mixing positional/named arguments is forbidden,
  skipping a field without a default value is an error.
- **There is no base initialisation in a constructor:** the base must have a default constructor (or
  default field values), otherwise the descendant is diagnosed. `Base.field = v` in a constructor is an
  assignment into an already created base sub-object, not initialisation (warning `-Wbase-field-init`).
- **Virtual destructor:** `@[virtual@] ~Name` — required for correct deletion of a descendant through
  a base reference.

## Virtual methods and polymorphism

- `@[virtual@]` — a virtual method (body optional; without a body — pure virtual, C++ `= 0`).
- `@[override@]` — overrides a virtual base method (name and signature are checked).
- `@[final@]` — forbids overriding: on a method (a descendant cannot override it) or on a class (it
  cannot be inherited from).
- Copying a polymorphic object by value into a base-type variable slices the dynamic type — warning
  `-Wslicing` (`ignore|warning|error`); an exact dynamic cast is `~~>`/`~~>?`.

**Const methods.** A method with `^` / `@[const@]` is a C++ `const` method: writing to fields is
forbidden by semantic checks; a field marked `@[mutable@]` may be modified.

```python
C ::= :Class{
    x : Int32 := 0;
    @[mutable@] cache : Int32 := 0;
    @[const@] bump() : Int32 := { return x; };
};
```

## References and ownership cycles

Fields may be reference fields (`shared`/`weak`/`unique`, see [Memory management](../safety/memory/)).
Ownership cycles are rejected statically: `-Wrecursive-shared` (a cycle with a `shared` edge — broken by
`weak`), `-Wrecursive-unique` (mutual `unique` ownership), `-Wrecursive-value` (recursion by value —
infinite size). The diagnostics are errors by default. A `unique` self-reference is not diagnosed. The
module import graph is a DAG (module cycles are forbidden), so mutually nominal types are expressed via
a common module, a forward handle or `:Any`.

## Extending classes {#class-extension}

A class is extended with new methods and replacements of existing members **without changing the
original definition** — by a free function in the type's name area (`Type:: { ... }`):

```python
Box ::= :Class { value: Int32 := 0; get(): Int32 := { return value; }; };

Box:: {
    doubled(b: Box): Int32 := { return b.value * 2; };   # new method
    @[supersede@] get(b: Box): Int32 := { return b.value + 1; };  # member replacement
};

b := :Box();
b.doubled();       # called as a method; explicit form — Box::doubled(b)
```

- The extension area is only the area of the full type name (`Box::`, `trust::Str::`); there is no
  argument-dependent lookup (ADL).
- A name and signature match with an existing member without `@[supersede@]` is a compile error.
- Works for user classes, built-in types (`Str::`, `Float64::`) and native C++ classes; private members
  are not accessible to the extension.
- The receiver in a dot call must match exactly, be a base class or a reference.

A ready-to-run example (string extension, `@[supersede@]` and C++ ABI export) is in the
[playground](/en/playground/?file=supersede).

## Operator overloading {#operators}

An operator is declared by a **system name** — a literal (`` `==` ``, `` `[]` ``, `` `()` ``) or its
dunder analogue (`_eq_`, `_getitem_`, `_call_`). Inside a class it is a method, at the top level — a free
function. The symbol remains sugar in expressions: `a == b` ≡ `_eq_(a, b)`, `a[i]` ≡ `_getitem_(a, i)`,
`a(5)` ≡ `_call_(a, 5)`; direct calls `_eq_(a, b)` are allowed too.

| Operators | Dunder | Forms |
|---|---|---|
| comparison `== != < > <= >=` | `_eq_` `_ne_` `_lt_` `_gt_` `_le_` `_ge_` | member and free |
| strict comparison `=== !==` | `_eqexact_` `_neexact_` | member and free |
| call / index `` () `` / `[]` | `_call_` / `_getitem_` | member only; `[]` — 1..N indices |
| subscript assignment `lhs[k] = v` | `_setitem_` | member only |
| member access `.` | `_dot_` | member only (see below) |
| arithmetic `+ - * / %` | `_add_` `_sub_` `_mul_` `_div_` `_mod_` | member and free |
| integer division `//` `//=` | `_floordiv_` `_ifloordiv_` | member and free |
| bitwise `.&. .\|. .^. .<. .>>. .>.` | `_and_` `_or_` `_xor_` `_shl_` `_shr_` `_lshr_` | member and free |
| unary `-` / `+` / `.~.` | `_neg_` / `_pos_` / `_invert_` | member and free |
| compound assignment `+= -= *= /= //= %=` | `_iadd_` `_isub_` `_imul_` `_idiv_` `_ifloordiv_` `_imod_` | member and free |
| dereference `*` | `_deref_` | member and free |
| `++` / `--` | `_inc_` / `_dec_` | member and free |
| logical conversion (for `!`/`!!`) | `Bool` | member only; no parameters |

Rules: the glyphs `*`, `-`, `+` are overloaded by arity (unary ↔ binary); `//`/`//=` and `.>.` have no
C++ analogue — a named call is generated; logical `&&`/`||` are not overloaded, `!x` is a logical
conversion (a user type provides a declared `Bool` conversion); a free operator must have at least one
parameter of a user type. Overloading is a set of signatures of one system name: different parameter
types are allowed, an exact duplicate or a difference only in the return type is an error.

### Overloadable member access (`.`) {#dot-operator}

A method `_dot_(name: StrChar): T` is a **fallback**: a declared field or method with that name always
has priority; `_dot_` is called only when ordinary member lookup found nothing (the result must be a
statically known type; with no matching member and no `_dot_` — a compile error).

```python
Proxy ::= :Class{
    _dot_(name: StrChar): Int32 := { ... };   # obj.anything → _dot_(obj, "anything")
};
```

The current implementation boundaries are in
[Implementation status and limitations](../status/).
