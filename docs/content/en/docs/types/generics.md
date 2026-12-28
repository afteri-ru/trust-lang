---
title: Generic programming
tags: [syntax, generics]
weight: 50
# draft: true
---

In *TrustLang* templates are implemented through **type parameters** and their substitution into declarations of
functions, classes and native templates. The syntax is very similar to C++ template syntax.
Moreover, C++ templates can also be TrustLang objects when they are imported.

This is type-level metaprogramming. [Macros](../syntax/macros/) are a syntactic extension: they
expand before the AST and the type system, do not see data types and do not replace generic programming.

## Generic functions {#generic-functions}

A function with type parameters (`<T>`, `<T,U>`) infers them from argument types at the call site.
In C++ the function is generated as `template <typename T>`, and the call is instantiated with explicit type arguments:

```trust
<T> id(x: T): T := { return x; };

a  : Int32 := 5;
r  : Int32 := id(a);      # T := Int32 -> id<int32_t>(static_cast<int32_t>(a))
v0 : Any := 5;
v  : Any := id(v0);       # T := Any   -> id<trust::Any>(v0)  (:Any — a concrete type)
```

In the **body** of a function a type parameter with a class bound (`<T:Base>`) accepts types only for the [given bound](/en/docs/types/constraints/):
fields, methods, `[]` and declared operators are looked up from the instantiated type.

## Native templates {#native-template}

A canonical C++ template type is available through its header module and used with its C++ name:

```trust
\\stdcpp\vector();

v := :std::vector<Int32>(1, 2, 3);
# → #include <vector>
# → std::vector<int32_t> v = std::vector<int32_t>(1, 2, 3);
```

The C++ header is included on template use, only when the type is actually used.

### Type template {#type-template}

The `::=` operator creates a NEW type (a typed template):

```trust
copy ::= :std::vector<Int32>;
x:copy := [1, 2, 3,];
# → using copy = trust::Nominal<struct copy_tag, std::vector<int32_t>>;
```

## Native template classes (forward declaration) {#native-template-class}

Interfaces of native C++ templates with members are declared as an alias via `::-` with an **explicit implementation**;
for standard templates they are already provided by `\\stdcpp\...` modules:

```trust
\\stdcpp\utility();
\\stdcpp\string();

p : std::pair<:Int32, :std::string> := :std::pair<:Int32, :std::string>(1, "x");
# → #include <utility>
# → std::pair<int32_t, std::string>  p = ...;
# p.first / p.second — fields
```

A custom native template is declared in the same form:

```trust
@include("my_box.h")
<T> my_box ::- %my::Box<T> {
    .value: T := ...;
};
```

More — [Native types](../types/native/).

### Importing standard library templates {#stdcpp}

Ready-made interfaces of native STL templates are available as modules `\\stdcpp\<header>();` repeating C++ headers:
`\\stdcpp\vector();` → `std::vector<T>`, `\\stdcpp\map();` → `std::map<K,V>`, etc.
A standard library name is used as an ordinary native template name:

```trust
\\std();
\\stdcpp\vector();
\\stdcpp\utility();

v : :std::vector<Int32> := [1, 2, 3,];            # → std::vector<int32_t, std::allocator<int32_t>>
p : std::pair<:Int32,:Int32> := pair(3:Int32, 4:Int32);  # → std::pair<int32_t, int32_t>
# p.first / p.second — fields
```

## User-defined template classes {#class-template}

A user class can be made templated: type parameters are given to the left of the declaration
(`<T>` or `<T,U>`) and used in fields/methods as ordinary types. The compiler generates a C++
`template <typename T> struct`, and a use instantiates a concrete instantiation (`Box<int32_t>`):

```trust
<T> :Box ::= :Class{
    value: T := _;
    get(): T := { return value; };
    set(v: T): Void := { value = v; };
};

b : Box<Int32> := Box();     # → template <typename T> struct Box { T value; ... };
b.set(42);                   # → Box<int32_t> b = Box<int32_t>();
```

A template class can be inherited: `<T> :Derived ::= :Base<:T>{ ... }` → `struct Derived : public Base<T>`.

```trust
<N:Int32> :Box ::= :Class{ get(): Int32 := { return N; }; };
a : Box<5> := Box();     # → template <int32_t N> struct Box { ... };
b : Box<6> := Box();     # another instantiation (N=6)
```

Bounds of type parameters (`<T:Bound>`) are implemented as for generic functions.
A description of the syntax and how to specify constraints for [types](constraints/#bounds).

### Struct templates (POD) {#struct-template}

`:Struct` can be templated too (`<T> :Point ::= :Struct{ x: T := _; y: T := _; }`).
The POD check is generated for a **concrete instantiation**:

```cpp
template <typename T> struct Point { T x; T y; };
Point<int32_t> p = Point<int32_t>(1, 2);
static_assert(std::is_trivial_v<Point<int32_t>> && std::is_standard_layout_v<Point<int32_t>>,
              "trust: Struct 'Point' must be POD");
```

### Template class constructor {#class-template-ctor}

A constructor is written with the short form `Box(args)` — the C++ name of the instantiation is taken from the target
type of the context (variable annotation/the LHS type of an assignment), so an empty list works too. Or with the explicit
form `:Box<Int32>(args)` (similarly to `:std::vector<Int32>(...)` for native templates):

```trust
b : Box<Int32> := Box();          # → Box<int32_t> b = Box<int32_t>();
b  = Box(7);                      # → b = Box<int32_t>(7);
c : Box<Int32> := :Box<Int32>(5); # → Box<int32_t> c = Box<int32_t>(5);

v := :std::vector<Int32>(1, 2, 3);     # → std::vector<int32_t> v = std::vector<int32_t>(1, 2, 3);
```

The type is always given with the `:` sigil, including a multi-parameter native template and its
constructor: `std::map<:std::string,:Int32>` in an annotation, `:std::map<:std::string,:Int32>` in a value position.
The constructor form without a leading `:` is unsupported by design (indistinguishable from a `<` comparison).
Type arguments are written with the sigil (`:Int32`).

**Template FUNCTION specialisation.** Function specialisation is expressed by overloading: a concrete (non-generic)
function next to a generic template. The C++ rule applies "with EQUAL conversion sequences
a non-template is preferred over a template" — for an argument of the exact type the concrete function is chosen.

**Full specialisation of a template CLASS.** For concrete type arguments an own form of the
class can be given: the declaration target is written with pattern arguments (`:Box<:Int32>`), and no type parameters
are given to the left. The compiler generates a `template <>` specialisation, and instantiation `Box<Int32>` chooses its form:

```trust
<T> :Box ::= :Class{ value: T := _; };

:Box<:Int32> ::= :Class{ value: Int32 := _; spec(): Int32 := { return 100; }; };
# → template <> struct Box<int32_t> { int32_t value; ... };

b : Box<Int32> := Box();     # will choose the Box<int32_t> specialisation
```
