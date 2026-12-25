---
title: Native types
weight: 9
tags: [types, collections]
---

## Native data types
Native (machine) data can be both variables and functions. A native name is written with a leading
percent sign "**%**" and is allowed **only on the right** — as a declaration target:
on import the trust name of the object is given on the **left**
(`sqr(x:Float64):Float64 := %std::sqrt...;`).

In the case of variables, this is binary data that is located in one continuous region of machine memory
at a certain address and has a strictly defined format.

To use existing libraries, you must either import a native object,
thereby creating a TrustLang object but with an implementation in another language, for example C/C++,
or make a forward declaration of the native object.

## Importing native objects {#import}

**Import** is the binding of a **trust name** of a function/variable to the **name of an existing native**
function/variable. Unlike a [forward declaration](#native), an imported function
is registered under **its own** trust name, and its **name and arguments may differ** from the name
and arguments of the imported native function.

The syntax is the same as for the [creation](/en/docs/operators/create/) of ordinary objects, only the right operand
specifies the name of the native object. The types of the arguments and of the return value are always specified explicitly.

- If the types of the registered and the native function coincide (no conversion is required), the native name
  can be specified with an **ellipsis** — it means that **the arguments of the call repeat the arguments of the left
  signature** (they need not be duplicated):

  ```trust
  sqr(x:Float64):Float64 := %std::sqrt...;   # arguments like those of sqr
  ```

- In the general case, the arguments and the type of the imported function are specified **explicitly**; during generation, a
  call of the right function is inserted, and, if necessary, the arguments are cast via `static_cast`:

  ```trust
  sqr(x:Float64):Float64 := %std::sqrt(x:Float128, true):Float128;
  ```

On import, the arguments are automatically converted to the native types of the imported function. The import can
be performed at program compile time or at runtime (dynamic library loading).

```python
fopen(filename:StrChar, modes:StrChar):Int64 := %fopen...;
fclose(f:Int64):Int32 := %fclose...;
fflush(f:Int64):Int32 := %fflush...;
fprintf(f:Int64, format:StrChar, ...):Int32 := %fprintf...;
```

If a native function/variable requires linking an external library, the name of the library
is specified by the attribute `@[link("name")@]` before the declaration. The attribute adds the flag `-l<name>`
to the linking step (build.conf `LIBS`). The existence of the symbol/library is **not checked** —
it is the linker's responsibility. Only static linking is supported.

```trust
@[link("m")@]
fsqrt(x:Float64):Float64 := %sqrt...;

@[link("z")@]
fcrc(crc:UInt32):UInt32 := %crc32...;
```

If a native declaration/type requires including a C++ header, specify it with the attribute
`@[include("name")@]` before the declaration (or with the mnemonic `@include("name")` without `;`). A bare name →
a quoted include `#include "name"` (project headers); the angle form is requested with a full `<...>` wrapping
(`@[include("<vector>")@]` → `#include <vector>`); an argument wrapped in `"..."`/`<...>` — the directive as is.
An unclosed delimiter (a leading `<`/`"` without the matching closing one) is an error. The header
is generated into the generated C++ only together with this declaration:

```trust
@include("cstdlib")
abort(x:Int32):Void := %abort...;   # the header is needed for the external symbol
```

> The generator of interface modules from C++ headers is the `trust-import` utility (shipped
> with the compiler, see `manual/trust-import.md`). It creates a `.src` with native import
> declarations and `@[include]`, transfers C++ documentation comments and follows the unified
> TrustLang attribute matrix.

## Forward declaration {#native}

Any declaration (`:=`) creates a trust entity; the native implementation is specified **on the right**
by the `%cpp` target (`name(...):T := %cpp ...;`) or by the `@[export("name")@]` attribute for exporting
a trust implementation. A bare `name(...):T := ...;` is a forward declaration of a trust function
(not a native binding): the definition must be in the same file.

The rule of linking a native target: a name **without** `::` (`%sqrt`, `%open`, `%abs`) — a **C symbol**
(`extern "C"`); a name **with** `::` (`%std::sqrt`) — a **C++ symbol**.

```trust
open(path:StrChar, flags:Int32):Int32 := %open...;
close(fd:Int32):Int32 := %close...;
read(fd:Int32, buf:StrChar, cnt:SizeT):SizeT := %read...;

fd:Int32 := 0;
fd = open("foo.txt", 0);   # trust-name call; the implementation is an external symbol
```

### Other native types (status)

The user-defined types `Enum`/`Variant`/`Tuple` are described in [Dictionaries and sets](../types/dicts/).

### C-compatible enumeration (`:Enum` + `@[export("TAG")@]`) {#cenum}

The C representation of an enumeration is not a separate type: an `:Enum` with an **integer** value type
(a signed/unsigned machine integer) is emitted as a plain C++ `enum`:
`enum TAG : <underlying> { MEMBER = value, ... };` (unscoped, fixed underlying — deterministic ABI).
The exact C tag is set by `@[export("TAG")@]` (a plain name without `::`); without it the tag is derived
from the Trust name. `@[export("TAG")@]` on an `:Enum` with a non-integer value type is a severity
error (`requires an integer value type`, Error by default; `-Wenum-export-integral=ignore` ignores the
tag and keeps the enum Wrapped).

The `count`/`fromName`/`fromValue` helpers exist for both representations: for the C representation they
are free functions in the enum name scope (`TAG$::count()`, `TAG$::fromName(...)`,
`TAG$::fromValue(...)`), and printing is the `printData` ADL point next to the enum. An `:Enum` with a
non-integer value type (`Bool`, strings, `Rational`, …) remains the `trust::Enum` C++ wrapper.

```trust
@[export("SassValueKind")@] Kind ::= (Null:Int32=0, Bool:Int32=1, Number:Int32=2,):Enum;
# -> enum SassValueKind : int32_t {Null = 0, Bool = 1, Number = 2};
```

## Raw pointer and function-pointer fields in trust classes {#raw-pointer-fields}

Raw pointers/references (`@[reftype("ptr")@]`, `@[reftype("ref")@]`) and function pointers in
**trust-class fields** are forbidden: such a pointer may outlive its owner — a UB risk (diagnostic
`native pointer/reference field ... is not supported in a trust class`). Typical legacy-AST fields
(`Env*`, `Native_Function`, `void* cookie`, `Sass_Function_Entry`) are ported without weakening the
guarantees:

| Legacy field | Safe recipe |
|---|---|
| non-owning `Env*`/parent node | `shared<Env>`/`weak<Env>` (if ownership can be expressed) or an arena index/`Vector` index |
| `Native_Function` (function pointer) | `UInt64` handle/index into a callback table; the table lives in a C++ adapter or a native `::-` class |
| `void*`/`Sass_Function_Entry` (`cookie`) | `UInt64` handle (0 = null) + `handle_to_ptr`/`ptr_to_handle` at the C++ boundary |
| the whole class holds raw pointers | keep the class as a native `@[include]`/`::-` import and replace methods one by one |

A `UInt64` handle loses type/ABI safety: convert it to a pointer in a single wrapper at the C++
boundary (and check for null).

```trust
@[include("legacy_ast.hpp")@]
LegacyDef ::= :Class {
    env: UInt64 := 0;          # Env* (0 = null)
    native_fn: UInt64 := 0;    # Native_Function
    cookie: UInt64 := 0;       # void*
};
@[include("legacy_ast.hpp")@]
legacy_ptr_of(h: UInt64): @[reftype("ptr")@] Char := %legacy_ptr_of ...;
```


## Native template types

Any native C++ template type can be declared in TrustLang code (registration during AST analysis);
the C++ header is included on-use when the type is used. The declaration is a prefix of type parameters
+ the native C++ name:

```trust
@include("vector")
<T> vector ::- %std::vector { };    # trust type vector<T> ↔ C++ std::vector

v: vector<Int32> := [1, 2, 3,];
# → #include <vector>  +  std::vector<int32_t> c_v = std::vector<int32_t>{1, 2, 3};
```

A type argument is a bare name `Int32` (a soft warning about the sigil `:`) or an explicit type
`:Int32`/`:MyClass`/`:MyClass<:Int8>`. If the C++ name coincides with a built-in container
(`std::vector`/`std::array` from `:Array`), a soft diagnostic is issued, and the instantiation is resolved
through the built-in type. More — [Generics](/en/docs/types/generics/).

## Forward declaration of native classes {#native-class}

A native C++ class (not a template) can be used in TrustLang code through a **forward
declaration** by analogy with the forward declaration of functions: the trust name of the class is bound to the native
C++ name, and the interface members (methods, fields, constructors, static members) are described in the body
`{ ... }`. The class body does **not** contain an implementation — each member is a forward declaration (`:= ...`):
the class is defined in the C++ header, which is included on-use through the attribute `@[include@]`.

```trust
@include("string")
String ::- %std::string {          # trust class String ↔ C++ std::string
    size(): UInt64 := ...;         # object method → s.size()
    empty(): Bool := ...;          # object method → s.empty()
    c_str(): @[reftype(ptr)@] Char^ := ...;       # object method → s.c_str()
    data: @[reftype(ptr)@] Char^ := ...;          # object field → s.data
};
```

Syntax:

- **`String ::- %std::string { ... };`** — the RHS must have `%` (the C++ name without `%`). The trust
  name of the class is to the left of `::=`.
- **Members** (all — forward, `:= ...`); the C++ name of a member is the owner projection, `%` is forbidden:
  - `name(...):Ret := ...;` — an object method → `obj.name(...)`;
  - `@::st(...):Ret := ...;` — a **static method** of the class (the name with `::`; `@::` → `ns::Class::`) → `Cls::st(...)`;
  - `field:Type := ...;` — an object field → `obj.field`;
  - `@::static_field:Type := ...;` — a **static field** → `Cls::static_field`;
  - `:Type ::- T;` — a **member type** of the class (a C++ nested type, e.g. `value_type`): introduces
    the short type name inside the body and `Cls::Type` outside; for a native template it is addressed as
    `Cls<Args>::Type` (see below).
- **Native binding `%name`:** the name after `%` is an external C++ name and is **protected from macro
  substitution** (a macro with the same name is not expanded; the same applies to `%a::b`). The `.%name`
  form (a native field through a dot) is **invalid** — members are accessed by their plain name
  (`obj.name`, `obj.name()`).
- **Classification:** a static member — the name contains `::` (specified as `@::name`); an instance member — without `::`.
  The correct registration of an instance member is a leading dot (`.name`); without it — the diagnostic
  `-Wclass-member-dot` (default `ignore`; `-Wclass-member-dot=warning|error`).
- **Access to a static member:** `Cls::name` (namespace style, without a warning) or `Cls.name`
  (as to a field) → `cppName::name`; the access `Cls.name` issues `-Wstatic-member-as-field` (by default
  `warning`; `-Wstatic-member-as-field=ignore|error`).
- **A static member of a template instance in value position** is addressed directly, without an instance
  alias: `:Type<Args>::st(...)` (the `::` form) or `:Type<Args>.st(...)` (the `.` form, no warning) →
  `<C++ instance name>::st(...)`.
- The attribute `@[include("header")@]` (or the mnemonic `@include("header")`) before the declaration
  includes the C++ header **only when** this type is used (on-use).

**A native class is reused as an import.** An existing C++ class is attached as an import definition
(operator `::-`): a trust entity is created whose name exactly matches the native C++ class name, with
its imported methods. The compiler translates accesses into the **native methods** of that C++ class — no
separate C++ class (wrapper) is generated, the existing C++ class is used. Creation and use of the trust
entity do **not** depend on the names matching.

```trust
@include("string")
MyStr ::- %std::string {
    size(): UInt64 := ...;
    data: @[reftype(ptr)@] Char^ := ...;   # object field → s.data
};

s: MyStr := MyStr("hello");              # constructor → std::string("hello")
n: UInt64 := s.size();                   # method → (c_s).size
d: @[reftype(ptr)@] Char^ := s.data;                    # field → (c_s).data
# → #include <string>
```

## Defining members of an external class: a member body in a `::-` import {#native-class-member-impl}

**The case.** A large C++ class (e.g. `Parser` ~100 KB or `Base64VLQ`) is migrated to TrustLang
**method by method**. The class is declared as a `::-` import (its interface is a projection of the
existing C++ class): members that stay in C++ are forward declarations (`:= ...;`); the member whose
implementation **we** provide is given **with a body** (`:= { ... }`). This is a *member-level export*:
compiler generates an **out-of-class definition** of that member (`<Ret> <Owner>::<member>(...) { ... }`)
in the module's implementation artifact (`.cppt`); no wrapper class is generated — the existing C++
class is used. The migrated method's definition is removed from the **project's own C++ sources**
(the project that TrustLang compiles) — the generated `.cppt` takes its place. The external
class/header is left untouched: we merely **provide** the definition of one of its declared members.

> This is a special case of [class extension](class/#class-extension): the same member can be added or
> replaced by an extension `Type:: { f(recv: Type, ...) }` (replacement requires `@[supersede@]`);
> here we only provide the implementation of a member already declared in C++, leaving the external
> class and header unchanged.

```trust
@include("parser.h")
Sass::Parser ::- %Sass::Parser {            # trust name == C++ name → a pure alias (no wrapper)
    tokenize(s: StrChar): Token := ...;      # forward — the implementation stays in C++ (project's parser.cpp)
    parse(s: StrChar): Expr := {             # a member WITH a body → we provide the implementation
        t := $0.tokenize(s);                 # call ANOTHER member of THIS object (implementation in C++)
        return Expr(t);
    };
};
# → in `.cppt`: Expr Sass::Parser::parse(trust::StrChar s) { ... (*this).tokenize(s) ... }
#   (the `parse` definition in the project's C++ sources is no longer needed)
```

Inside a method body the current object is the pseudo-variable `$0` (as in user-class methods);
compiler generates the receiver `(*this)`. Calls to **other** members of the same class go through an object:

```trust
p := Sass::Parser();                         # constructor → C++ Sass::Parser
a := p.parse("a + b");                       # our method (definition — in the generated `.cppt`)
b := p.tokenize("x");                        # a member implemented in C++
```

This also works for `const` methods (`^`/`@[const@]`) and for an instance member of any class; for a
**static** member use the `@::name(...)` form. The signature and ABI are checked exactly: the
out-of-class definition will not compile if it does not match the declaration from the C++ header
(the responsibility of the target C++ compiler, ).

**Restriction.** A body can be given **only** to a member declared in the C++ header: an external
class **cannot be extended with new members** (a new member has no C++ declaration — the out-of-class
definition will not compile). For a **created** wrapper class (`::=`) a member body is disallowed —
no C++ declaration is generated, the body would be silently lost (hence it is an error).

## Forward declaration of native template classes {#native-class-template}

A native C++ template class is declared in the same way, but with type parameters on the left and an **explicit
implementation** through the instantiation `%std::pair<T1,T2>` on the right (the main form):

```trust
@include("utility")
<T1,T2> Pair ::- %std::pair<T1,T2> {    # trust template Pair ↔ std::pair
    first(): T1 := ...;                 # Pair<A,B>.first
    second(): T2 := ...;                # Pair<A,B>.second
};

p: Pair<Int32, StrChar> := ...;
# → std::pair<int32_t, std::string> + #include <utility>
```

Both forms are supported: explicit (`Pair ::- %std::pair<T1,T2> { ... };`) and generalized
(`<T1,T2> Pair ::= <T1,T2> %std::pair { ... };`).

### Member types {#member-types}

Inside the body of a native class/template you can declare a **member type** — an alias to an existing
type (a C++ nested type, e.g. `value_type`): `:Type ::- T;`. A member type participates in analysis as an
ordinary type (in method signatures, variable annotations) and is addressed by the short name inside the
body, and as `Cls::Type` outside. For a native **template** it is addressed per instance
(`Cls<Args>::Type`); the type parameters in its declaration are substituted with the instance arguments.

```trust
@include("map")
<K,V> MapLike ::- %std::map<K,V> {
    :value_type ::- :std::pair<K,V>;   # for an instance — std::pair<K,V> with K/V substituted
    at(k: K): V := ...;
};

m: MapLike<Int32, StrChar> := ...;
v: MapLike<Int32, StrChar>::value_type := ...;   # → std::pair<int32_t, std::string>
```

Member types can also be addressed as a **chain**: `Owner<...>::A::B::…` — each successive member type is
looked up on the type produced by the previous step (with type-argument substitution at each step):

```trust
<K,V> Pair ::- %std::pair<K,V> {
    :first_type ::- :K;
    :second_type ::- :V;
};
<K,V> Outer ::- %std::pair<K,V> {
    :element ::- :Pair<:K,:V>;
};

# → int32_t (Outer<Int32,Int8>::element = Pair<Int32,Int8>; ::first_type = Int32)
x: Outer<Int32,Int8>::element::first_type := ...;
```

Only the **alias** form (`:Type ::- T;`) is supported: a nested record/enum/variant in an import body is
not expressible (no C++ class is generated on the import side) and produces an explicit compilation error.

### Logical conversion and extension members {#native-class-extensions}

- **`Bool: Bool := ...;`** — the logical conversion of a native type; in C++ it is translated into the
  contextual conversion `static_cast<bool>(x)` (a real `operator bool`, including `explicit`), so
  `!x`/`!!x`/conditions work without a wrapper.
- **Extension member**: a member with a native binding to a **free function** (`raw(): T := %trust::fn;`)
  is implemented by a separate trust function (including a template one) for that type; the compiler generates
  `<fn>((obj), args)` instead of an object method, so the native class ABI is unchanged.
- **A static method of a native template** is declared once (`@::st(...) := ...;`) and is available through
  an instance alias (`Alias<...>`); in C++ — `<C++ instance name>::st(...)`.

## Operators of an imported class {#native-class-operators}

Operators of a native class are declared with a **symbol literal** (`` `[]` ``, `` `==` ``, …) without a
manual dunder name — as for [user-defined classes](class/#operators):

- **member operator** (`` `[]` ``, `` `` ``, `` `==` `` of a type where C++ defines `operator…` as a MEMBER)
  is declared in the `::-` body without a native binding; the C++ symbol is derived from the operator symbol
  (`` `[]`(i: UInt64): Char := ...; `` → `(s)[i]`);
- **free operator** (C++ defines `operator…` as a FREE function, e.g. `std::string` comparisons) is declared
  **without a body** at the top level of the module that declares the type (module isolation): there is no
  trust implementation, the C++ symbol (`operator==` etc.) is provided by C++ itself, the call is generated
  **infix** and resolved through ADL:

> **All operator forms of a native type** (unary/binary/compound/`++`/`--`/comparisons/arithmetic) are
> generated INFIX (or `++(x)`/`(x)++`) — regardless of whether the C++ operator is a member or a free
> function; `(a).operator==(b)` is not expressible for free C++ operators. An operator with no C++ form
> (`//` etc.) requires a binding to a free function (`:= %fn`). `Bool()` → `static_cast<bool>(x)`.

```trust
\\stdcpp\string();

# Member `[]`:
#   string ::- %std::string { `[]`(i: UInt64): Char := ...; };
# Free comparisons (in the stdcpp\string module itself):
_eq_(a: @[reftype("ref")@] std::string^, b: @[reftype("ref")@] std::string^): Bool := ...;

a: std::string := std::string("x");
b: std::string := std::string("y");
c := a[0];        # → (a)[static_cast<uint64_t>(0)]
r := a == b;      # → (static_cast<std::string&>(a) == static_cast<std::string&>(b)), ADL → std::operator==
```

Limitations: an explicit native binding of an operator (`%std::operator==`) is inexpressible (the symbol
breaks the native name). Operators over an instance of a native **template** with several parameters
(`std::map<K,V>`) are supported: template parameters are distinguished by INDEX, operator instantiation
substitutes K→args[0], V→args[1], and module isolation binds the operator to the abstract template's module.

## Ready-made STL aliases: `\stdcpp;` {#stdcpp}

The `\\stdcpp\<header>;` modules of the stdlib package are named after the C++ **headers**
(`\\stdcpp\string`, `\\stdcpp\string_view`, `\\stdcpp\vector`, `\\stdcpp\array`,
`\\stdcpp\map`) and provide native-class interfaces under their own C++ names: `std::string`,
`std::wstring`, `std::string_view`, `std::vector<T>`, `std::array<T,N>`, `std::map<K,V>` — with on-use
`@[include(...)@]`. The trust name matches the qualified C++ name, so no wrapper class is generated (the
existing C++ class is used; see [above](#native-class)). For `std::string`/`std::string_view`/`std::map`
the interface is declared directly in `.src`; `std::vector`/`std::array` are **qualified aliases** of the
built-in markers (`:std::vector ::- :Vector;`, `:std::array ::- :Array;`): the interface/growth is owned by
the SINGLE `builtin/vector.src`/`builtin/array.src`. Unification with a built-in container is by the
alias' **identity**, with no built-in names hard-coded in the compiler.

```trust
\\stdcpp\string();
\\stdcpp\array();
\\stdcpp\map();

s: std::string := std::string("hello");
n: UInt64 := s.size();                 # → (s).size, ABI: std::string
v: std::vector<Int32> := [1, 2, 3,];   # → std::vector<int32_t>
a: std::array<Int8,3> := :Array(1, 2, 3);    # → std::array<int8_t, 3>
```

## Integration with C/C++: embed inserts and overview (interaction)

*TrustLang* is deeply integrated with the C/C++ ecosystem: direct function calls,
embedding of C++ code, use of the standard library and calls of *TrustLang* functions
from C++.

Ready, runnable examples — in the playground: [native functions](/en/playground/?file=native_functions),
[native linking](/en/playground/?file=native_link).

## Import and export: `@[export("…")@]` / `forward` {#export}

```trust
abs(x:Int32):Int32 := %abs ...;        # import: implementation is the external C symbol abs
@[export("ns::fib")@] fib(n:Int32):Int32 := { ... };   # export under a C++ name
forward later():Int32                  # later():Int32 := ...;
```

- `@[export("name")@]` — **export**: the trust implementation is published in C++ under the given
  name. Applies to a **free function or a top-level variable**, and also to a class **static datum**
  of a value type or an owning reference (`shared`/`unique`) that is immutable
  (`@[export("Owner::MEMBER")@] @[const@] @::MEMBER : Int32 := 0;` → the symbol `<Owner>::<MEMBER>`
  with default visibility). A non-owning reference (would escape its lifetime) or a mutable static
  datum is explicitly rejected. Class static **methods** are published through the
  **owner-type projection**, with no per-member `@[export@]`.
  - **A name without `::` — C-ABI symbol (linker synonym):** the real trust/C++ name (source) is
    KEPT (the module interface/header stay consistent; internal linkage uses the real name), while
    the external symbol `name` is published through an `asm` label (no wrapper, zero cost). The
    signature type must be C-compatible (strings/classes/templates → error by default).
  - **A name with `::` — C++ linkage (namespace rename):** the trust implementation is published
    under the full C++ name.
  Requires a definition (body/initializer); an empty name (`@[export("")@]`) and the attribute on a
  type/class/lambda are errors.
- **Namespace reachability of the export name:** `@[export("a::b")@]` is valid only when the path
  `a::b` is reachable from the enclosing namespace: inside `Sass:: { ... }` the name must start with
  `Sass::` (otherwise a semantic error `export name ... is not reachable from the enclosing
  namespace`, including imported modules). To export into another namespace, declare the function at
  module top level (as in the example above) or use a name within the current namespace; for a native
  type bridge use the `::-` alias (`Node ::- %legacy::Node { ... };`).
- **Direct C++ ABI export with `std::string` (drop-in TU replacement).** Import the type
  (`\\stdcpp\string();`) and export under the exact C++ name — `std::string` by value,
  `@[reftype("ref")@] std::string^` → `const std::string&`, `@[reftype("ptr")@] std::string` → pointer:
  ```trust
  \\stdcpp\string();
  @[export("Sass::Util::rtrim")@]
  trustRtrim(s: std::string): std::string := { return std::string(Sass::Util::rtrim(:StrChar(s))); };
  @[export("Sass::Util::unvendor")@]
  trustUnvendor(name: @[reftype("ref")@] std::string^): std::string := { return std::string(Sass::Util::unvendor(:StrChar(name))); };
  ```
  `nm -C lib.a` shows the exact original symbols (`Sass::Util::rtrim(std::string)`,
  `Sass::Util::unvendor(std::string const&)`); existing C++ headers and call-sites stay unchanged.
  Limitation: mangling matches only for the same `std::string` type (a custom allocator needs a header
  alias, see the native class import section). A runnable example — [class_extension](/en/playground/?file=class_extension).
- `forward` — **forward declaration of a trust function/variable** (`name := ...;`); the definition
  must be in the same file (see [File interface](../syntax/hierarchy/#file-interface)).
- Import is specified only by the RHS target: `name(...):T := %cpp ...;`; a bare
  `name(...):T := ...;` is a forward declaration of a trust function.

The difference between a declaration, an alias and a native binding is summarized in the table
[Declaration, definition and alias](../operators/create/#declaration-vs-alias).

## Embedding C++ code: the blocks `{% ... %}`

```trust
{% for (int i = 0; i < 10; ++i) { printf("%d\n", i); } %}
```

Native syntax is inserted into the output C++ code directly.

## Attributes of native declarations

- `@[link("name")@]` — add `-l<name>` to linking.
- `@[include("header")@]` — include the C++ header for a native declaration/type. A bare name
  (`@[include("header.hpp")@]`) → a quoted include `#include "header.hpp"`; the angle form is
  requested with a full `<...>` wrapping (`@[include("<vector>")@]` → `#include <vector>`); an argument wrapped in `"..."`/`<...>` →
  the directive as is (`#include "my/header.h"` / `#include <cstdlib>`). An unclosed delimiter is an error. The header is generated into the
  generated C++ only together with the declaration (not globally). The mnemonic `@include("name")`
  (without `;`, before a declaration) expands into this attribute.
- `@[libstd@]` — link with the standard library.
- `@[format("printf", ...)@]` — check the arguments against the printf format string.
- **Scope dependency** — `@[include("...")@]`/`@[link("...")@]` before a namespace block
  (`std:: { ... }`) applies to ALL objects of the scope: the header/`-l` is included on-use when any
  declaration from it is used. Other attributes are not allowed on a scope.

```trust
@[include("<stdexcept>")@]
std:: {
    logic_error ::- %std::logic_error { };
    out_of_range ::- %std::out_of_range { };
};
```

An example of including the header of a native function:

```trust
@include("cstdlib")
abort(x:Int32):Void := %abort...;   # → #include <cstdlib>; the symbol is external
```

## Linking

The linking of a native target depends on the presence of `::` in its name: without `::`
(`%sqrt`) — `extern "C"` (a C symbol of libc/libm); with `::` (`%std::sqrt`) — C++ linking
without `extern "C"`. More about C++ generation — in [Architecture](../architecture/).

## Type-compatibility matrix at the C/C++ boundary

Linkage rule: a native name **without** `::` — C linkage (`extern "C"`), **with** `::` — C++ linkage.
C linkage accepts only C-compatible types; others require C++ linkage.

| Type at the boundary | `@[export@]` without `::` (C linkage) | `@[export("a::b")@]` (C++ linkage) |
|---|---|---|
| Primitive (`Int32`/`Float64`/`Bool()`/…) | yes | yes |
| Pointer `@[reftype(ptr)@] T^` | yes | yes |
| `:StrChar` and string families | no | yes |
| Template/namespace type (`:Array`, `Str`, user class) | no | yes |
| `:Optional<T>` | no | yes |

Strings at the C boundary are passed as "pointer + length". `:StrChar` is `trust::StrChar`, not
`std::string`: an exact C++ ABI at the seam is reached with an adapter or the C-linkage form.

## Links

- [Generic programming](generics/)
- [Code blocks](../syntax/concept/#block)

## Native template types and template classes

C++ template types and native classes/template classes are declared through type parameters and a forward interface of methods. Details — in [Generic programming](generics/).

