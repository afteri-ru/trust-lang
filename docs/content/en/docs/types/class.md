---
title: Classes
weight: 5
tags: [types, oop, collections]
aliases:
  - /en/docs/types/class-extension/
---

The data type `:Class` is similar to a dictionary, but all its fields must have names (access to properties by
index is also possible). When creating an instance of a class, a new type is created that copies the properties and
methods of all parents. Unlike a dictionary, the set of fields of a class is determined at compile time
and can only be extended relative to the parent types.

**Status:** the basic `:Struct` (strictly POD) and `:Class` (inheritance) are implemented, generated in C++ as
`struct`; virtual methods `@[virtual@]`/`@[override@]`, user constructors and destructors are implemented.
Static members (`Type::Name`, `@::`). Template operators are in the backlog. Of the "object-oriented" types, the enumerations
`:Enum`, the variants `:Variant` and the tuples `:Tuple` are also implemented (see [Dictionaries and sets](dicts/)), as well as
the forward declaration of native C++ classes (`String ::- %std::string { ... };` — see
[Native types](native/)) and user **template classes** (`<T> :Box ::= :Class{...}` — see
[Generic programming](generics/#class-template)). The current implementation boundaries — in
[Implementation status](../status/).

The declaration of `:Struct`/`:Class` — via `::=` with a body whose members are specified by the operator `:=`
(`Name ::= :Base{ ... };`):

```python
Point ::= :Struct{ x:Int32 := _; y:Int32 := _; };      # strictly POD; fields WITHOUT a value (`:= _`)
Animal ::= :Class{ name:Int32 := 0; speak():Int32 := { ... }; };  # Class: default is allowed
Dog ::= :Animal{ age:Int32 := _; };                    # inheritance (Class)
Iface ::= :Class ...;                                  # forward declaration (form without a body)
```

Both types are generated as a C++ `struct` (members are public by default); `:Struct` additionally gets a
`static_assert` for POD (`std::is_trivial_v && std::is_standard_layout_v`). The C++ access of
methods and fields is set by **standalone markers** in the class body (see
[Member access](#member-visibility)). A leading `_`/`__` in a member NAME stays a naming
convention (it affects autocompletion) and no longer restricts access. A bare member name (`obj.field`,
`obj.method()`) is transferred into a direct access to the `struct` member. An instance member can be
declared with a leading dot sigil (`.field:Int32 := 0;`, `.method:T := ...;`): the dot is an instance-member
marker and protects the name from macro substitution. Inside an instance method a member of the current object is
accessible without an explicit receiver — by its short name (`field`, `method()`) or via the dot sigil
(`.field`, `.method`): implicit receiver `$0` (C++ semantics; outside an instance method — a free function,
a static method, a lambda — it is diagnosed). Outside a method, field access requires an explicit object (`c.field`).

### Inheritance access {#inheritance-access}

In the parent class list, the inheritance access is specified by a **standalone marker** — an ordinary
list element that applies to ALL subsequent bases until the next switch (the enumeration order is kept):

| Marker | C++ | Macro |
|---|---|---|
| `::` | `public` | `public` |
| `_::` | `protected` | `protected` |
| `__::` | `private` | `private` |

The markers coincide with the namespace-area visibility markers
(see [Hierarchy](../syntax/hierarchy/#visibility)).

```python
:A ::= :Class{ a:Int32 := _; };
:B ::= :Class{ b:Int32 := _; };
:D ::= __::, :A, ::, :B{ };    # struct D : private A, public B
:E ::= protected, :A{ };       # struct E : protected A
```

The default without a marker is **`public` for all types**; `private`/`protected` are set only by an
explicit marker. Therefore built-in type implementations state a public base explicitly
(`StrChar = %trust::StrChar, ::, %std::string { ... }`). Any other area name in the marker position
(`foo::`) is a compilation error.
### Virtual inheritance {#virtual-inheritance}

A base type may be prefixed with the `@[virtual@]` attribute — C++ virtual inheritance (generated as
`: virtual public Base`). The virtual base sub-object is single for the whole hierarchy, which
removes the ambiguity of diamond inheritance:

```python
:A ::= :Class{ v:Int32 := 7; };
:B ::= @[virtual@] :A{ };
:C ::= @[virtual@] :A{ };
:D ::= :B, :C{ };          # struct D : public B, public C;  a single A sub-object
```

If a base is reached more than once along **non-virtual** paths, the compiler reports an error.
Two cases are distinguished:

- **Diamond** (`D → B → A`, `D → C → A` without `@[virtual@]` on the edges `B→A`/`C→A`): repeated
  inheritance requires virtual bases. For a **single** `A` sub-object, **every** edge leading into `A`
  must be virtual (a single non-virtual edge is enough to produce an extra sub-object). `virtual` is
  written on the edge in the derived class (as in C++, where virtualness is a property of the base
  specifier, not of the class itself; a class cannot be declared "always virtual").
- **Direct repetition** of a base in one list (`:A, :A`) is an error **regardless** of `@[virtual@]`:
  in C++ the same class cannot be listed as a direct base twice, and `virtual` does not fix it.



### Member access {#member-visibility}

The C++ access of **methods and fields** is set in the class body by the same **standalone marker** — a
separate member that applies to ALL subsequent methods/fields until the next switch:

| Marker | C++ | Macro |
|---|---|---|
| `::` | `public` | `public` |
| `_::` | `protected` | `protected` |
| `__::` | `private` | `private` |

The markers are the same as those of namespace areas and inheritance access. A marker is an ordinary body
member, so it ends with `;`. The default is **`public`**. Members are generated in C++ **in declaration order**
(a method may precede a field): when the level changes the compiler prints a
`public:`/`protected:`/`private:` section.

```python
Animal ::= :Class{
    name:Int32 := 1;
    speak():Int32 := { return name; };   # public (default)
    __::;                                # from here — private
    secret:Int32 := 2;
    hidden():Int32 := { return secret; };
    _::;                                 # from here — protected
    prot():Int32 := { return 3; };
    ::;                                  # public again
    open():Int32 := { return 4; };
};
```

Any other area name in the marker position (`foo::;`) is a compilation error.

**Access checking.** Accessing a `private` member outside its class, or a `protected` member outside the
class and its descendants, is a compilation error (as in C++), not a deferred C++ error. Inside the class any
own member is accessible; a base class's `protected` member is accessible from a descendant only through an
object of the descendant type (`o.prot()` where `o` has the descendant type).
### Nested types {#nested-types}

Inside a class body (`:Class{ … }` / `:Struct{ … }`) you can declare a **nested type** — the leading `:`
distinguishes a type declaration from a field/method (`:Type ::= …;`). The nested type belongs to the owner class:

- addressed from outside as `Class::Type`; by its short name `Type` it is visible only inside the class body;
- the nested type is a **true nested C++ type** (`Owner::Type`), not a separate global name;
- **all declaration kinds** are supported: `:Enum`, `:Variant`, `:CEnum`, a nested **record/class**
  (`:Type ::= :Class{ … };` → `struct Owner { struct Type { … }; }`) and a nested **alias**
  (`:Type ::= <T>;` — a new nominal name; `:Type ::- <T>;` — a second name, a synonym);
- aliases are generated as a C++ `using` inside the owner body, so the C++ identifier matches the trust name
  (`:Type ::= :Int32;` → `using Type = trust::Nominal<struct Type_tag, int32_t>;`;
  `:Type ::- :Int32;` → `using Type = int32_t;`); at the top level `::-` also generates a `using`;
- enum/variant members are addressable as `Class::Type.MEMBER` / `Class::Type.Alt`; `@print` works both
  inside the owner's methods and outside;
- a **template owner** (`<T> Box ::= :Class{ :Type ::= …; }`) is supported: out-of-class member
  definitions of the nested type get a `template<…>` header and the `Box<T>::Type::` qualification;
- limitations (explicit compilation error): a nested record **with its own** template parameter list, and
  addressing a template-owner nested type from outside (`Box<Int32>::Kind`), are not yet supported.

```python
Expression ::= :Class{
    :Type ::= (NONE=0, BOOLEAN=1,):Enum;   # nested enum; address — Expression::Type
    kind:Type := Type.NONE;                # short name inside the body
};

k := Expression::Type.BOOLEAN;             # qualified name from outside
```



Rules of values and declarations:

- `member := ...` — a **prototype/forward method** (a declaration without a body) inside a class definition; it may
  be completed by a definition of the same signature LATER in the class body (like a top-level forward — mutual
  recursion and independent member order). A class with a body
  (even if all methods are prototypes) is a **complete definition** (`struct c_Name { ... };`) —
  in C++ prototypes exist only inside a definition, not in a forward declaration.
- `member := _` — **absence of a value** (a field without a default value).
- `field:Type := <value>` — a field with a default value.
- `:Name ::= :Base ...;` (the form **without a body**) — a **forward declaration** → C++ incomplete type
  `struct c_Name;`. The type name is already registered and visible, therefore **later the same name can be
  defined further** (`:Name ::= :Base { ... };`); a repeated *definition* is an error. In C++ a forward declaration
  contains no members (neither fields nor methods); the type is incomplete.
- **Self-references are allowed (injected-class-name):** the record/class type name is visible inside its own
  body — in any `namespace` and regardless of member order (declaring a constructor `C(...)` does NOT hide the
  type `C`), so no forward declaration is needed:
  `:Node ::= :Class{ next : @[reftype("shared")@] Node := _; }`. References (`shared`/`weak`/`unique`-pointer)
  to an incomplete type are allowed; a value field of itself is an infinite-size error (see below).
- **Static members are accessible without qualification inside the type body:** `@::N` is read as `N` in a
  method/field (compiler addresses `Type::N`); outside the body — only `Type::N`.
- **`:=` declares a member, `=` assigns to an existing one:** a new member (field/method) is declared
  only with `:=`; the `member = value` form in a class body — an assignment to an existing member
  (inherited field / static member) — is not implemented yet and gives an explicit compile error.
- `field := ...` is not allowed: in C++ a data member cannot be forward-declared (it exists only in a definition).
  The general difference between declaration forms and aliases is in the table
  [Declaration, definition and alias](../operators/create/#declaration-vs-alias).

**Recursive/cyclic references in fields** are forbidden statically (the compiler `compiler`) so as not to
allow leaks and inexpressible types: `-Wrecursive-shared` — a cycle with a `shared` edge (refcount leak;
broken by a `weak` back-reference), `-Wrecursive-unique` — mutual `unique` ownership of two types,
`-Wrecursive-value` — recursion by value (`value`/default `unique` = inline, infinite size). All —
default `error`, switched by `-Wrecursive-*=ignore|warning|error`. `-Wrecursive-shared` is reported for each
owning `shared` field of a cycle participant (a self-cycle — one diagnostic, a cross/long cycle — one per
participant) and can be suppressed locally by position: `@_OPTION_PUSH_; @_OPTION_("recursive-shared","ignore"); … @_OPTION_POP_;`
(for a cross-cycle — on every participant; the pragma is a module/block statement and is placed BEFORE
the class declaration, not inside the member list). Self-reference by a `unique` pointer is a
legal owned list and is not diagnosed.

**Module loading** cycles are forbidden (the import graph is a DAG), so mutually recursive **nominal
types in different modules** cannot be expressed directly. Runtime data cycles (references between
objects) are allowed; for mutual types use a shared third module with the types, a forward handle,
or `:Any` on one side.

**Const methods and `@[mutable@]`.** A method with `^`/`@[const@]` is a C++ `const` method(): writing to
fields of the object from it is rejected by a semantic diagnostic; a field marked `@[mutable@]` (C++
`mutable`) may be modified from a const method (`@[mutable@] cache: Int32 := 0;`). The rule also applies
to writes through the explicit receiver:

```trust
C ::= :Class{
    x : Int32 := 0;
    @[mutable@] cache : Int32 := 0;
    @[const@] bump() : Int32 := {
        self.x = self.x + 1;   # semantic error: a const method writes the unmarked field 'x'
        self.cache = self.cache + 1;  # allowed: the field is marked @[mutable@]
        return self.x;
    };
};
```

**Base initialization in a constructor.** A constructor initializes direct bases with leading `:Base(args);`
statements at the start of its body (one per base; order as in C++):
`B(v: Int32) := { :A(v); self.b = v; };` — generates `B(int32_t v) : A(v) { ... }`.
A base without `:Base(args);` must have a default constructor (or default field values), otherwise the derived
class is diagnosed semantically up front (`base class ... has no default constructor ...`). Assigning
`Base.field = v` in the derived constructor writes into the already-constructed base subobject, NOT initializes
the base: a warning `-Wbase-field-init` with fix-it `self.field` is generated. Inherited fields in derived methods
are accessible by their short name through the implicit receiver `$0` (C++ semantics), or explicitly via
`self.<field>`.

For **`:Struct`** (strictly POD) a default field value is **forbidden** by the compiler (NSDMI violates
triviality): the field is declared as `field:Type := _;`. For **`:Class`** the field value is not checked —
both `:= <value>` (generated as a C++ default member initializer) and `:= _` (without an initializer) are allowed.

Virtual methods (`@[virtual@]`) and overriding (`@[override@]`) are **implemented**: `@[virtual@]` marks a
virtual method (the body is optional; without a body it is pure virtual, C++ `= 0`), `@[override@]` overrides a
virtual method of a base class (matching name and signature are checked). `@[final@]` forbids overriding:
on a method (the method must be virtual) descendants cannot override it (C++ `final`), on a `:Class`
type it cannot be inherited from (C++ `struct Name final`).

Copying a value of a **polymorphic** object into a by-value variable of its base type "slices" the dynamic
type (the base copy constructor is called): the compiler generates the `-Wslicing` warning
(`-Wslicing=ignore|warning|error`). An upcast through a reference/pointer and a copy of a **non-polymorphic**
base are not diagnosed; the exact dynamic cast is available via the `~~>`/`~~>?` operators.

A **constructor** is a method named after the class itself (`Res(i:Int32) := { id = i; };`), a **destructor**
is `~Name` (`~Res := { ... };`); both translate to a C++ constructor/destructor and are called
automatically (structural construction `Res(args)` and destruction on scope exit). A **virtual destructor**
is declared `@[virtual@] ~Name` (C++ `virtual ~C`) and is required for correct polymorphic deletion of a
derived object through a base reference.

**Named/default constructor arguments.** Declared constructors accept named and default arguments in both
`Rec(...)` and `:Rec(...)` forms (`Rec(.b=2, .a=1)`, `Rec(1)` when `b` has a default; a default may reference
only earlier parameters). If a record/class has **no** declared constructor, named arguments are aggregate
field initialization: `:Point(.y=2, .x=1)` generates a C++20 designated initializer `Point{.x = 1, .y = 2}` in field
declaration order. Mixing positional and named arguments is forbidden; omitting a field with no default value
is an error; a target standard below C++20 is reported as a diagnostic.

## Class extension {#class-extension}

TrustLang lets you extend a class with new methods and replace existing members **without changing
the class definition**. An extension is declared as a free function in the type's namespace area
(`Type:: { ... }`), but is called with the usual dot notation — as a method of that type.

An extension is allowed **only in the class definition area with the full type name**: for `Box` it is
`Box::`, for `trust::Str` — only `trust::Str::` (nested in `trust`). No other namespace area makes the
function a method of the type.

### Adding a method

```trust
\std();

Box ::= :Class { value: Int32 := 0; };

Box:: {
    doubled(b: Box): Int32 := { return b.value * 2; };   # a new method
};

@main(): Int32 := {
    b := :Box();
    @print("{}\n", b.doubled());    # called as a type method
    return 0;
};
```

Extensions work for user-defined classes, built-in types (`Float64:: { ... }`, `Str:: { ... }`)
and native C++ classes — the original class and its header stay unchanged. An extension is a free
function: it can access only public members of the type. In generated C++, extension methods live in the
namespace with the full class name (`Str$` for `Str`).

### Replacing an existing member

To replace a declared member with the same signature, mark the extension with `@[supersede@]`.
Without the attribute, a name collision with an existing member is a compile-time error: silent
replacement of an implementation is forbidden.

```trust
\std();

Box ::= :Class {
    value: Int32 := 0;
    get(): Int32 := { return value; };
};

Box:: {
    @[supersede@]
    get(b: Box): Int32 := { return b.value + 1; };   # replaces Box.get
};

@main(): Int32 := {
    b := :Box();
    @print("{}\n", b.get());
    return 0;
};
```

A different name or signature adds a new method or overload; no attribute is needed.
The explicit call form is `Box::doubled(b)`.

### Native class

For a native class (`::-` import), an extension is declared in the same type-name area; for a member
already declared in the C++ header, the implementation may be provided in the `::-` import body — see
[defining members of an external class](native/#native-class-member-impl). No wrapper class is
generated; the existing C++ class and header stay unchanged.

### Limitations

- An extension is declared only in its type's namespace area; there is no argument-based lookup (ADL).
- A dot-call receiver must match exactly, be a base class, or be a reference; other implicit
  conversions are not applied.
- For `:Variant` and type-set values (`:A + :B`) the matching implementation is chosen by the active
  alternative at run time; for `:Any` and open types use `match` or an explicit cast.
- Extensions cannot access private members of the class.

A ready-to-run example (string extension, `@[supersede@]` and C++ ABI export) is in the [playground](/en/playground/?file=class_extension).

## Operator overloading {#operators}

An operator is declared with a **system name** — the literal `` `==` ``, `` `[]` ``, `` `` `` or its
dunder equivalent `_eq_`, `_getitem_`, `_call_`. There are no direct symbols in the grammar:
use the literal for conflicting forms (`` `[]` ``, `` `` ``, `` `++` ``, `` `--` ``, `` `*` ``) and
the dunder equivalent for free operators. In a class body — as a method; at file top level — as a
free function. A glyph literal shared by two arities (`*`, `-`) denotes the PRIMARY form
(`` `*` `` → `_deref_`, `` `-` `` → `_sub_`); declare the other form (`_mul_`/`_neg_`) by dunder.

```python
Point ::= :Class{
    x: Int32 := _;
    `==`(o: Point): Bool := { ... };          # member → C++ operator==
    `()`(i: Int32): Int32 := { ... };         # operator()  (member only)
    `[]`(i: Int32): Int32 := { ... };         # operator[]  (member only)
};

_ne_(a: Point, b: Point): Bool := { ... };  # free operator (dunder equivalent)
```

A system-name literal is not a program identifier: `` `==` `` and `_eq_` denote one identity. The
symbol (`==`, `[]`, ``, …) remains syntax sugar: `a == b` is equivalent to `_eq_(a, b)`, `a[i]` —
`_getitem_(a, i)`, `a(5)` — `_call_(a, 5)`. Direct calls `_eq_(a,b)` / `a._eq_(b)` are also
allowed.

Code generation: **all operators are implemented uniformly through the symbolic identifier** — an
operator's identity is its system name (`_eq_`, `_floordiv_`, …), while the symbol (`==`, `[]`,
``, …) remains syntax sugar. The C++-specific spelling `operator<sym>` is generated **only for
operators that exist in C++** (`_eq_` → `operator==`, `_getitem_` → `operator[]`,
`_call_` → `operator()`), and is the target C++ realization of the operator identified by its system
name (without an intermediate wrapper — there is no second computation path). For operators that do not
exist in C++ (`//`, `//=`), `operator…` is **not** generated — their target realization by identifier is a
named function that the call site invokes directly. Overload
selection is always performed by the compiler; the chosen signature is bound explicitly
(`static_cast`), so C++ never selects the overload again. The system name never appears in C++ as an
identifier (names with `__` are reserved).

Overloading is a normal **signature set** of one system name: different parameter types are allowed
(including several `_eq_`, `_add_`, `_getitem_`, `_call_` in one type). An exact signature
duplicate is an error; overloading on the return type alone is impossible (C++ compatibility).
Implemented:

| Operators | Dunder | Forms |
|---|---|---|
| comparison `== != < > <= >=` | `_eq_` `_ne_` `_lt_` `_gt_` `_le_` `_ge_` | member and free |
| strict comparison `=== !==` | `_eqexact_` `_neexact_` | member and free; no `operator…` (no C++ counterpart) |
| call/index `` / `[]` | `_call_` / `_getitem_` | member only; `[]` is variadic (1..N indices, `t[i,j]`) |
| subscript assignment `lhs[k] = v` | `_setitem_` | member only; N indices + value (insert-on-write); no `operator…` (named implementation) |
| member access `.` | `_dot_` | member only; form `_dot_(name: StrChar): T`; no `operator…` (C++ has no `operator.`), the call is the named function `_dot_` |
| arithmetic `+ - * / %` | `_add_` `_sub_` `_mul_` `_div_` `_mod_` | member and free |
| integer division `//` `//=` | `_floordiv_` `_ifloordiv_` | member and free; no `operator…` (no C++ counterpart) |
| bitwise `.&. .|. .^. .<. .>>. .>.` | `_and_` `_or_` `_xor_` `_shl_` `_shr_` `_lshr_` | member and free |
| unary `-` / `+` / `.~.` | `_neg_` / `_pos_` / `_invert_` | member and free |
| compound assignment `+= -= *= /= //= %=` | `_iadd_` `_isub_` `_imul_` `_idiv_` `_ifloordiv_` `_imod_` | member and free |
| dereference `*` | `_deref_` | member and free |
| prefix/postfix `++` / `--` | `_inc_` / `_dec_` | member and free; a free receiver must be a mutable reference; the postfix dummy must be `Int32` |
| logical conversion (for `!`/`!!`) | `Bool` | member only; no parameters; returns `Bool` |

The glyphs `*`, `-` and `+` are overloaded by **arity** (unary `_deref_`/`_neg_`/`_pos_` ↔ binary `_mul_`/`_sub_`/`_add_`).
Integer division `//`/`//=` is overloadable via `_floordiv_`/`_ifloordiv_`; since `operator//` does not
exist in C++, no `operator…` is generated for them — the call invokes the operator directly by its
identifier (a named function). Logical `&&`/`||` are `Bool`-only (not overloadable); `!x` is a logical
conversion to `Bool` (not overloadable; for a user type — a declared `Bool` conversion). A free operator must have at least one user-defined parameter type. Dotted
glyphs are translated into dot-free C++ spelling: `.&.` → `operator&`, `.~.` → `operator~`, `.>>.` → `operator>>`;
`.>.` (logical shift) has no C++ counterpart (C++ does not distinguish logical/arithmetic `>>`) and is
realized as the named function `trust::_lshr_`, so `.>>.` and `.>.` can coexist on one type. Template operators (`<T> _eq_(...)`) are supported — overload selection is
template-aware.

### Overloadable member access (`.`) {#dot-operator}

The dot operator does not exist in C++, but in TrustLang it can be overloaded with a method
`_dot_(name: StrChar): T` — this is a **fallback**: a declared field or method with that name always
takes priority; `_dot_` is called only when the normal member lookup finds nothing. The member name is
passed as a compile-time string literal, the result must be a statically known type (for a call
`obj.m(args)` it must be callable, e.g. `:Function<...>`). All resolution and checks are performed by
the compiler; with no matching member and no `_dot_` there is an explicit compile-time error (never
reaching compiler). Since C++ has no `operator.`, the generated call is the named call
`(obj)._dot_("name")` (and `((obj)._dot_("m"))(args)` for a method).

```python
Proxy ::= :Class{
    _dot_(name: StrChar): Int32 := { ... };   # obj.anything → _dot_(obj, "anything")
};
```

Usage is checked at the analysis stage: comparison/call/indexing require a declared operator on the type
(otherwise — a compilation error, not a C++ error). The member and free forms of one symbol form
**one overload set**: the choice follows the usual conversion rules (C++), so both forms compete on
equal terms and ambiguity arises only for incomparable best candidates. Operators support **contracts**
(`trust_pre`/`trust_post`, like functions and methods).

The free form of **compound assignment** (`+= -= *= /= //= %=`): the first parameter (receiver) must be
a **mutable reference** (`@[reftype("ref")@]`, C++ `T&`) — like the free `operator+=(T&, const T&)` in
C++. A by-value receiver would mutate a copy and is diagnosed as an error (no silent no-op).


