---
title: Standard and GNU C++ attributes
tags: [syntax, attributes, compiler]
description: TrustLang @[...@] attributes for C++ declarations ([[nodiscard]], [[deprecated]], [[gnu::...]]) and their emission into generated code
weight: 40
---

TrustLang `@[...@]` attributes apply to declarations and statements and describe contracts for the
compiler and/or the code generator. The attributes listed here are **generated into C++** in the
standard syntax: ISO attributes as `[[...]]`, the GNU set as `[[gnu::...]]` (supported by clang and g++).

## Standard C++ attributes

| Attribute | C++ | Applies to |
|---|---|---|
| `@[nodiscard@]` / `@[nodiscard("reason")@]` | `[[nodiscard]]` / `[[nodiscard("reason")]]` | function/method, type (`struct`/class/enum) |
| `@[deprecated@]` / `@[deprecated("reason")@]` | `[[deprecated]]` / `[[deprecated("reason")]]` | function/method, variable/field, type, nominal type alias (`::=`), `:Enum`/`:Variant` member |
| `@[maybe_unused@]` | `[[maybe_unused]]` | function/method, variable/field, parameter, type, nominal type alias, `:Enum`/`:Variant` member |
| `@[no_unique_address@]` | `[[no_unique_address]]` | non-static data member only |
| `@[likely@]` / `@[unlikely@]` | `[[likely]]` / `[[unlikely]]` | `if` only (annotates the then-branch) |

```python
@[nodiscard@] compute(x:Int32):Int32 := { return x + 1; };

: @[deprecated("use Point2")@] Point ::= :Struct{ x:Int32 := _; };

@[no_unique_address@] :Wrapper ::= :Struct{ tag:Empty := _; };
```

Besides generating `[[deprecated]]`, using a marked entity raises a **language warning** (`-Wdeprecated`):
its message is the text of `@[deprecated("…")@]`, or a generic message when the text is absent.

For `if`, the attribute goes before the `-->` marker:

```python
[a > 0] @[likely@] --> { use(a); };
```

`likely` and `unlikely` are mutually exclusive. There is no separate attribute for the `else`
branch — invert the condition instead. `nodiscard` requires a non-void return type and is not
applicable to a destructor (C++ accepts it but ignores it).

`@[inline@]` is the C++ `inline` specifier (a keyword, not `[[…]]`): it allows multiple definitions and
hints at inlining. Applicable to a function/method (generated as `inline` in the declaration specifiers).

`@[enable_shared_from_this@]` (on `:Class`) — the class derives from `std::enable_shared_from_this<C>`
and its methods can call `shared_from_this(): shared<C>` and `weak_from_this(): weak<C>` (the control
block is attached when the object is created through `shared`; a call outside a marked class method is
an error). In a `@[const@]` method the result is `shared<const C>`/`weak<const C>` (mirroring the C++
const overloads).

## GNU attributes

| Attribute | C++ | Applies to |
|---|---|---|
| `@[always_inline@]` | `[[gnu::always_inline]]` | function/method |
| `@[noinline@]` | `[[gnu::noinline]]` | function/method |
| `@[flatten@]` | `[[gnu::flatten]]` | function/method |
| `@[used@]` | `[[gnu::used]]` | function/method, module-level variable, `:Variant` or Wrapped `:Enum` member (non-integer value type) |
| `@[unused@]` | `[[gnu::unused]]` | function/method, variable, field, parameter, `:Enum`/`:Variant` member |
| `@[visibility("...")@]` | `[[gnu::visibility("...")]]` | function/method, module-level variable, type, `:Enum`/`:Variant` member |
| `@[aligned(N)@]` | `[[gnu::aligned(N)]]` | variable (module-level and local), field, type, `:Enum`/`:Variant` member |
| `@[packed@]` | `[[gnu::packed]]` | type, field |
| `@[section("...")@]` | `[[gnu::section("...")]]` | function/method, module-level variable, `:Variant` or Wrapped `:Enum` member (non-integer value type) |
| `@[hot@]` / `@[cold@]` | `[[gnu::hot]]` / `[[gnu::cold]]` | function/method |

Restrictions:
- `always_inline` and `noinline` are mutually exclusive; so are `inline` and `noinline`; `packed` and `aligned` on one declaration are too.
- `aligned(N)`: `N` is a positive power of two no larger than 268435456 (the object-file limit of the
  second compiler of the target matrix); `visibility` is `default`, `hidden`, `protected` or
  `internal`; `section` is a non-empty section name.
- `hot`/`cold` are also read by the optimization stage (representation choice); `cold` forbids specialization.
- On a **local** variable only `deprecated`, `maybe_unused` and `aligned` are expressible:
  `used`/`section` require non-local storage and `visibility` is ignored on a local variable, so
  these combinations are rejected by semantics.
  Dictionary/array literal elements and destructuring assignment targets are not declarations,
  so standard attributes on them are rejected.
  Destructuring declaration targets (`a, b := ...`) are local variables (same set); destructuring
  assignment targets (`a, b = ...`) are not declarations, so attributes on them are rejected.
- `used` on a `:Variant`/Wrapped `:Enum` member (a static const member) is generated on its out-of-class
  definition (that is the only place where C++ accepts the attribute without a warning).
- In an integer `:Enum` (the C representation) members are plain C++ enumerators: enumerator attributes
  are generated AFTER the name (`MEMBER [[deprecated]] = value`); `deprecated`/`maybe_unused`/`unused`/
  `visibility`/`aligned` apply, while `used`/`section` (variable-only attributes) are rejected by a
  configurable diagnostic (`-Wenum-member-attr=ignore` — not emitted; export tags —
  `-Wenum-export-tag=ignore` / `-Wenum-export-tag-is=ignore`).

```python
@[always_inline@] @[hot@] fast(x:Int32):Int32 := { return x; };

@[aligned(16)@] counter:Int32 := 0;

: @[packed@] Packet ::= :Struct{ a:Int32 := _; b:Int32 := _; };
```

## Expression-operator attributes

An attribute is written **before the operator token** — after the left operand:

- binary: `a @[attr@] <op> b` (e.g. `(x) @[inbounds@] + 2`, `a @[attr@] == b`);
- prefix: `@[attr@] <op> a` (e.g. `@[inbounds@] -x`, `@[attr@] !x`);
- index: `obj @[inbounds@] [i]`.

The attribute belongs to the operator itself. `@[inbounds@]` applies **only to the index operator** `[]`:

- **`@[inbounds@]`** — opt-in unchecked access: instead of the checked `trust::seq_at(obj, i)`
  (range check, negative index counted from the end) it generates the direct `(obj)[i]`. It applies only to
  indexing of a bounds-checked built-in container (`Array`/`Str`); on a slice `a[i..j]`, on a
  declaration/type, and on a binary/prefix operator it is an **error** (`-Winbounds-attr`, Error).
  Index correctness becomes the program's responsibility (e.g. when the index is statically proven).

```python
a := [10, 20, 30,];
b := a[1];                # trust::seq_at(a, 1) — checked
c := a @[inbounds@] [2];   # (a)[2] — unchecked (index guaranteed)
```

> **Limitation (LR(1)).** The index attribute and the binary/prefix attribute both follow the left
> operand; a single `@[` token cannot distinguish them. The resolution picks the index attribute, so a
> binary/prefix attribute on a **bare name** on the left requires parentheses: `(x) @[attr@] + 2`
> (parentheses fold the name into an expression). `x @[attr@] + 2` without parentheses is a syntax error.
> A do-while attribute (on a block body) is `{ ... } @[attr@] <-> [cond]`.

## Applicability restrictions

An attribute on an unsuitable carrier is an **error** (never silently ignored): e.g. `@[nodiscard@]`
on a variable, `@[no_unique_address@]` on a parameter, `@[likely@]` on a loop, `@[hot@]` on a statement. Attributes on a **type
use** (a variable/parameter annotation) are rejected: attributes belong to declarations. A `::-`
synonym and a named type set have no C++ declaration, so standard attributes are inexpressible there.
Native function/variable imports, function name aliases (`:-`) and native-class interface members do not
generate a C++ declaration, so standard attributes are rejected on them as well.

Language-level attributes with a C++ effect (`@[const@]`, `@[thread_local@]`, `@[comptime@]`,
`@[virtual@]`, `@[override@]`, `@[supersede@]`, `@[final@]`) are checked by the same applicability matrix: `@[const@]` is valid on a
variable/field/parameter and on a type usage (`x : @[const@] Int32`) as well as on a native-class
interface member (`^`); `@[const@]` on a method is the C++ `const` qualifier (not on a
constructor/destructor); a method called on a const object / `const T&` receiver (`@[reftype("ref")@] T^`)
must be marked `@[const@]`/`^` — otherwise a semantic error `mutating method ... cannot be called on a
const receiver`; `@[thread_local@]` — on module/local variables; `@[comptime@]` — on a
function/method, a module variable and a static class member (the C++ qualifier is derived from
carrier × `comptime` × `const`: function → `consteval`; variable + `^` → `constexpr`, without
`^` → `constinit`; static class member → `static constexpr`); `@[virtual@]` — on a method (including a virtual
destructor `@[virtual@] ~Name`), a base class and a native member; `@[override@]` — on methods only;
`@[supersede@]` — only on a free function in the type's namespace area (`Type:: { ... }`): explicitly
replaces an existing definition of a type member with the same signature (different from `@[override@]` for
virtual methods); a collision without the attribute, the attribute without a target and the attribute
outside a type namespace area are errors; `@[final@]` — on a method (forbids overriding in derived classes; the method must be virtual — via
`@[virtual@]`/`@[override@]` or by overriding a virtual base method) and on a `:Class` type (forbids
inheritance).

### Required C++ version (`@[cpp_std("c++NN")@]`)

`@[cpp_std("c++NN")@]` on a declaration (function/method/type/module variable) DECLARATIVELY requires a
target C++ standard no lower than the given one (`c++11`…`c++26`). The optional second argument sets the
standard in which the functionality is **deprecated/removed**:

```
@[cpp_std("c++17")@]            # available since C++17
@[cpp_std("c++17", "c++26")@]   # available since C++17, deprecated/removed from C++26 on
```

### Standard window on `@[include@]` and automatic `@[cpp_std@]`

`@[include("header"[, "c++NN"[, "c++MM"]])@]` may carry a target-standard WINDOW `[c++NN, c++MM)`: the
`#include` is generated only under a standard inside that window (e.g. a header available only from C++17).
If the declaration has NO explicit `@[cpp_std@]`, its usable window is DERIVED from the `@[include@]` window
(an explicit `@[cpp_std@]` takes priority), so `@[include(...,"c++17")@]` and `@[cpp_std("c++17")@]` need not be
duplicated. The `@[cpp_std@]` check runs ONLY on USE of the declaration, not on module load/re-export: a bare
`\std();` is not rejected under a lower standard because of re-exported C++20 types (`Iterator`/`AsyncTask`),
while their actual use is rejected.

Using the declaration under an unsuitable `--cpp-standard` is an **error** (fail-closed): below the
minimum, or at/after the "removed" standard. For example, `@[cpp_std("c++17")@]` on
`std::filesystem::path`.

**Namespace scopes.** The attribute on a namespace scope applies to all its declarations (like
`@[include@]`); a declaration's **local** `@[cpp_std@]` takes priority over the scope attribute. The check
runs on USE of the name: at a function/method call site (including a native import) and when the type is
actually used (not during the owning module's interface/header emission — that is load/re-export, not use);
the type is always registered. The argument value is validated (a level from the standards table).

A lambda is not a declaration: standard attributes on its parameters are valid only where expressible
(`maybe_unused`, `const`); attributes on the parameter type, the return type or a capture are
rejected (captures are not declarations with C++ attributes).

Not implemented (no language construct or toolchain support): `[[fallthrough]@]`, `[[assume(...)]]`,
`[[carries_dependency]]`, `[[indeterminate]]`. On `:Enum`/`:Variant` members the set from the tables above
(`deprecated`, `maybe_unused`, `unused`, `used`, `visibility`, `aligned`, `section`) is supported;
any other attribute on a member is rejected.