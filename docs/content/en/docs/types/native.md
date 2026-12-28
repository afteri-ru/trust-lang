---
title: Native types and C++ integration
weight: 9
tags: [types, collections, native]
description: Import and export of C/C++ functions, classes and templates, C++ embedding and linking
---

*TrustLang* works with C/C++ directly: it calls native functions, uses existing C++ classes and
templates, exports its own implementations to C++ and embeds C++ code. A native name is written with a
leading percent sign `%` and given **to the right** of the creation operator; the trust name is given
**to the left**.

## Brief {#brief}

- import of a function/variable: `sqr(x:Float64):Float64 := %std::sqrt...;`;
- connecting a library and a header: `@[link("m")@]`, `@[include("<cmath>")@]`;
- a native C++ class/template: `String ::- %std::string { ... };`;
- exporting an own function to C++: `@[export("ns::fib")@] fib(n:Int32):Int32 := { ... };`;
- ready STL interfaces: `\\stdcpp\string();`, `\\stdcpp\vector();` and others;
- embedding C++: `{% for (int i = 0; i < 10; ++i) { ... } %}`.

## Importing native objects {#import}

An **import** binds a **trust name** of a function/variable to the name of an existing native function or
variable. Argument types and the return type are always given explicitly.

If the types match and no conversion is needed, the native name can be given with an **ellipsis** —
the call arguments repeat the arguments of the left signature:

```trust
sqr(x:Float64):Float64 := %std::sqrt...;   # arguments as in sqr
```

In the general case the arguments and the type of the imported function are given explicitly; if needed, the arguments
are converted to native types:

```trust
sqr(x:Float64):Float64 := %std::sqrt(x:Float128, true):Float128;
```

```trust
fopen(filename:std::string, modes:std::string):Int64 := %fopen...;
fclose(f:Int64):Int32 := %fclose...;
fflush(f:Int64):Int32 := %fflush...;
fprintf(f:Int64, format:std::string, ...):Int32 := %fprintf...;
```

Linking rule: a name **without** `::` (`%sqrt`, `%open`) is a C symbol (`extern "C"`), a name **with** `::`
(`%std::sqrt`) is a C++ symbol.

## Linking and including headers {#link-include}

If a native function/variable requires an external library, specify it with the attribute `@[link("name")@]`
— it adds the flag `-l<name>` at the linking step. The existence of the symbol/library is not checked:
that is the linker's responsibility. Static linking is supported.

```trust
@[link("m")@]
fsqrt(x:Float64):Float64 := %sqrt...;
```

A C++ header is included with the attribute `@[include("name")@]` (or the mnemonic `@include("name")` before a
declaration). A bare name → `#include "name"`, the `<...>` form → `#include <vector>`:

```trust
@include("cstdlib")
abort(x:Int32):Void := %abort...;
```

> A generator of interface modules from C++ headers is the `trust-import` utility (see
> `manual/trust-import.md`). It creates a `.src` with native import declarations and `@[include]`.

## Native classes {#native-class}

Canonical C++ standard library classes are available under their C++ names through `\\stdcpp\<header>()` modules
(`\\stdcpp\string()` → `std::string`, `\\stdcpp\vector()` → `std::vector<T>`, etc. — see "Ready-made STL aliases" below).
A custom native C++ class (not a template) is used in TrustLang through a **forward declaration**:
the trust name is bound to the native C++ name, and the interface (methods, fields, constructors, static
members) is described in the `{ ... }` body. The body contains only forward declarations (`:= ...`): the class is
defined in a C++ header, which is included on use via `@[include@]`.

```trust
@include("parser.h")
Parser ::- %Parser {                   # trust name Parser ↔ C++ class Parser
    tokenize(s: std::string): Token := ...;  # object method → obj.tokenize(s)
    parse(s: std::string): Expr := ...;      # object method → obj.parse(s)
    position: UInt64 := ...;                 # object field → obj.position
};
```

Member syntax:

- `name(...):Ret := ...;` — object method → `obj.name(...)`;
- `@::st(...):Ret := ...;` — static method → `Cls::st(...)`;
- `field:Type := ...;` — object field → `obj.field`;
- `@::static_field:Type := ...;` — static field → `Cls::static_field`;
- `:Type ::- T;` — a member type of the class (a C++ nested type, e.g. `value_type`).

An imported class is reused as is: the compiler translates accesses into native
methods of the C++ class, no separate wrapper is generated.

```trust
\\stdcpp\string();
s : std::string := :std::string("hello");
n : UInt64 := s.size();          # method → (s).size()
data : @[reftype(ptr)@] Char^ := s.data();   # method → (s).data()
```

## Native templates {#native-class-template}

Canonical C++ templates (`std::pair`, `std::vector`, ...) are provided by `\\stdcpp\...` modules:

```trust
\\stdcpp\utility();
\\stdcpp\string();
p : std::pair<:Int32, :std::string> := :std::pair<:Int32, :std::string>(1, "x");
```

A custom native C++ template class is declared with type parameters on the left and an explicit implementation on the right:

```trust
@include("my_box.h")
<T> my_box ::- %my::Box<T> {
    .value: T := ...;
};
```

A template type without an interface (name only) is declared in the form `<T> wrapper ::- %my::Wrapper { };`.
More — [Generic programming](generics/).

## Completing native class members {#native-class-member-impl}

A large C++ class can be ported to TrustLang **method by method**. In a `::-` import, members
that remain in C++ are declared as forward (`:= ...;`), and the member whose implementation we provide —
**with a body** (`:= { ... }`). The compiler generates an out-of-class definition of that member for the
existing C++ class (no wrapper is created):

```trust
@include("parser.h")
Sass::Parser ::- %Sass::Parser {
    tokenize(s: std::string): Token := ...;      # forward — the implementation stays in C++
    parse(s: std::string): Expr := {             # member with a body — we provide the implementation
        t := $0.tokenize(s);
        return Expr(t);
    };
};
```

In the method body the current object is `$0`. An implementation is possible only for a member declared in the
C++ header; new members cannot be added to a native class (for that — the extension `Type:: { }`,
see [Classes](class/#class-extension)).

## Operators of an imported class {#native-class-operators}

Native class operators are declared with a symbolic literal (`` `[]` ``, `` `==` ``, …) — the same
way as for user classes:

```trust
\\stdcpp\string();

# member:  string ::- %std::string { `[]`(i: UInt64): Char := ...; };
# free comparisons are declared without a body in the type module:
_eq_(a: @[reftype("ref")@] std::string^, b: @[reftype("ref")@] std::string^): Bool := ...;

a: std::string := :std::string("x");
c := a[0];        # → (a)[static_cast<uint64_t>(0)]
```

## Ready STL aliases: `\\stdcpp\...` {#stdcpp}

Modules `\\stdcpp\<header>;` provide interfaces of native STL classes under their own C++ names
(`std::string`, `std::string_view` (C++11 fallback `trust::StringView`), `std::vector<T>`, `std::array<T,N>`, `std::span<T>` (C++11 fallback `trust::Span`), `std::optional<T>` (C++11 fallback `trust::Optional`), `std::expected<T,E>` (C++11 fallback `trust::Expected`), `std::bitset<N>`, `std::valarray<T>`, `std::map<K,V>`, `std::format`/`std::format_error` (C++11 fallback `trust::format`/`trust::FormatError`), `std::filesystem::path` (C++11 fallback `trust::Path`), `std::ratio`, `std::chrono::duration`, `std::numeric_limits`, `std::exception_ptr`, `std::reference_wrapper`)
with on-use header inclusion:

```trust
\\stdcpp\string();
\\stdcpp\string_view();
\\stdcpp\vector();
\\stdcpp\array();
\\stdcpp\optional();

s: std::string := :std::string("hello");
n: UInt64 := s.size();                 # → (s).size, ABI: std::string
v: std::vector<Int32> := [1, 2, 3,];   # → std::vector<int32_t>
a: std::array<Int8,3> := [1, 2, 3,];
```

## Import and export: `@[export("…")@]` {#export}

- **Import** — the native implementation on the right: `abs(x:Int32):Int32 := %abs ...;` (a C symbol) or
  `%std::sqrt` (a C++ symbol).
- **Export** — an own trust implementation is published to C++ under the given name:
  `@[export("ns::fib")@] fib(n:Int32):Int32 := { ... };`.
  - a name **without `::`** — a C-ABI symbol (the signature type must be C-compatible);
  - a name **with `::`** — publication under the full C++ name (a namespace rename).
- `forward later():Int32` / `later():Int32 := ...;` — a forward declaration of a trust function.
- Direct C++-ABI export with `std::string`: import the type (`\\stdcpp\string();`) and export
  the function under the exact C++ name — `std::string` by value,
  `@[reftype("ref")@] std::string^` → `const std::string&`.

A ready example — [class_extension](/en/playground/?file=class_extension); the difference between a declaration,
an alias and a native binding — in the [declaration table](../operators/create/#declaration-vs-alias).

## Embedding C++ code {#embed}

Native C++ code is inserted into the output C++ directly:

```trust
{% for (int i = 0; i < 10; ++i) { printf("%d\n", i); } %}
```

## Attributes of native declarations {#attributes}

- `@[link("name")@]` — add `-l<name>` to linking.
- `@[include("header")@]` — include a C++ header (only together with a declaration). The standard window
  `@[include("header", "c++NN")@]` restricts `#include` emission to a standard not lower than `c++NN` and
  emits the declaration's standard requirement (an explicit `@[cpp_std@]` overrides it).
- `@[libstd@]` — link with the standard library.
- `@[format("printf", ...)@]` — checking arguments against a printf format string.
- `@[cpp_std("c++NN")@]` — the required C++ standard for the declaration. The base project minimum is C++11:
  `@[cpp_std("c++11")]` requires nothing and is not written (no attribute = no requirements above the
  base); an explicit `c++11` makes sense only as lowering an inherited higher requirement.
- `@[include(...)@]`/`@[link(...)@]`/`@[cpp_std(...)@]` before a namespace block — including before the
  global namespace `:: { ... }` (free functions/operators of the global level) — apply to all
  its declarations; a local attribute overrides the inherited one.

## Type compatibility matrix at the C/C++ boundary {#abi-matrix}

Linking rule: a native object name **without** `::` — C linkage (`extern "C"`), **with** `::` —
C++ linkage. C linkage accepts only C-compatible types.

| Type at the boundary | `@[export@]` without `::` (C-linkage) | `@[export("a::b")@]` (C++-linkage) |
|---|---|---|
| Primitive (`Int32`/`Float64`/`Bool()`/…) | yes | yes |
| Pointer `@[reftype(ptr)@] T^` | yes | yes |
| `:std::string` and string families | no | yes |
| Template/namespace type (`std::array`, `std::basic_string`, a class) | no | yes |
| `:std::optional<T>` | no | yes |

Strings at the C boundary are passed as "pointer + length"; `:std::string` is C++ `std::string` (full C++
ABI, ABI-equivalent to `std::string`), so at the seam an adapter `(data, size)`, a C-linkage form, or a direct
export with `\\stdcpp\string()` (exact C++ mangling) suffices.
## See also {#see-also}

- [Classes and structures](class/)
- [Functions](funcs/)
- [Generic programming](generics/)
- [Memory management](../safety/memory/)
