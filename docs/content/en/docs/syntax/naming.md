---
title: Naming of objects
tags: [syntax, naming]
description:  Rules for naming variables, functions and data types
weight: 20
---

As names of objects and names of data types you can use letters, digits and underscores in any
combinations, provided that the first character of the name is not a digit.

A name cannot consist of a single underscore, since this is a special term used for service
purposes.

To avoid name collisions you can use a [namespace](/en/docs/syntax/hierarchy/)
and a [file structure](/en/docs/syntax/hierarchy/), which *TrustLang* supports simultaneously.
[Overriding](/en/docs/types/funcs/#overriding) and [overloading](/en/docs/types/funcs/#overload) of functions are allowed.

When [creating objects](/en/docs/operators/create/), the identifier name may contain one or several special
characters — qualifiers (or [sigils](https://en.wikipedia.org/wiki/Sigil_(computer_programming))), each of which has a fixed meaning.

### Name qualifiers {#sigil}
- '**@**' — the *at* prefix is used to indicate the name of a [macro](/en/docs/syntax/macros/),
        which is processed by the preprocessor before the syntax analysis of the program source text begins.
        Macros are written with `@` (`@main`, `@printf`, `@myMacro`, …). Keyword-macros from the
        `keywords` list (`true`, `false`, `finally`, `if`, `while`, …) are written **without** `@`.
- '**$**' — the dollar sign at the beginning of a **local (temporary) variable** name: `$x := expr;`. The lifetime
        of such a name is [limited by the language semantics](/en/docs/safety/memory/#rules) (local scope).
        The form `$::` is a synonym of the context macro `@::` (full name of the current namespace).
        A local name without the leading `$` is diagnosed as `Missing sigil` (`-Wsigil`, by default `warning`;
        suppress with `-Wno-sigil` or `-Wsigil=ignore`).
- '**::**' — the double colon separates [namespaces](/en/docs/syntax/hierarchy/)
        and is a sign of a *static* object whose value is preserved after leaving the current scope.
        If a name starts with '**::**', its scope will be global and it will be accessible from other program files.
- '**.**' — the *dot* sigil: the fused name `.name` denotes a field/method name or an argument label and
        **protects the identifier from macro substitution** (a macro cannot start with a sigil other than `@`).
        Allowed: in a `( … )` list as a named argument/element label (`.arg=value`, `.arg:Type`), in a class
        body as an instance member name (`.name`, `.method`), and in access after an object (`obj.name`).
        Inside an instance method `.name` without an object is an implicit access to the **current object** member `$0`
        (C++ semantics): `.name` → `$0.name`, `.method` → `$0.method`; outside an instance method
        (a free function, a static method, a lambda) `.name` without an object is diagnosed.
        The *dot* prefix can also be used when defining or calling a function to indicate the name of an argument
        that cannot be shadowed by a preprocessor macro. For example, an instance member whose name matches a
        macro name (`has`, `print`, `swap`, etc.) is declared and called with the dot sigil (`.has(...)` /
        `obj.has(...)`) and is not expanded by the macro; a bare macro name in an identifier position is diagnosed.
- '**\\**' — the *backslash* at the beginning of a name denotes a file or group path:
        `\file` — a file in the project root, `\\group\...` — a group directory, `\\\pkg\...` — a package;
        subsequent separators are a single `\`. See [files, groups and packages](/en/docs/syntax/hierarchy/).
- '**:**' — the colon at the beginning of a term denotes the name of a data [type](/en/docs/types/) or a constructor of a [class](/en/docs/types/class/), which is always *static*
- '**%**' — the *percent sign* marks the **RHS target** of a native binding in a declaration (`name := %cpp...;`); the left-hand name is always a trust identifier (see [Native types](/en/docs/types/native/))

### Naming conventions (recommendations) {#conventions}

Recommended name style. It is not syntactically required and is checked by the optional compiler
`-Wnaming` (off by default; when enabled, all categories are reported at `warning` level).

- **Classes, structs, type declarations** — `PascalCase`: `TokenStream`, `Point`.
- **Namespaces and modules** — lowercase: `trust::parser`, `ns::sub` (a module name — lowercase Latin
  letters, digits and `_`).
- **Template definitions** (instantiated into concrete types) — prefix `T`: `TBigInteger`, `TRational`;
  the concrete instantiated type — without `T`: `BigInteger`, `Rational`.
- **Functions and methods** — `camelCase`, the name contains a verb: `parseToken`, `getAsInteger`.
- **Local variables** — `$` sigil (temporary name) and `snake_case`: `$token_count`.
- **Class fields** — `snake_case` (`token_list`).
- **Constants** — `kPascalCase` (`kMaxTokens`).
- **Enum values** — `PascalCase` (`Integer`, `Circle`).
- **Predicates and boolean values** — `is`/`has` prefix: `isZero`, `hasField`.
- **Macros** — `@` sigil, except keyword-macros from the `keywords` list, which are written without
  `@`; a macro name is `camelCase` (`@myMacro`), constant macros are `@ALL_CAPS` (`@BUFFER_SIZE`).
- **Operators** are declared with a backtick literal — `` `==` ``, `` `[]` ``, `` `` `` — and not
  with a reserved dunder name (`_eq_`, `_getitem_`, `_call_`); dunder is only for forced forms
  (the second arity `_mul_`/`_neg_`, free forms).
- **Algorithmic constructs** are written with DSL keywords (`if`, `while`, `match`, …), not with the
  raw symbolic form.
- **Smart pointers (ownership)** are denoted by markers: `shared` — `&*`, `weak` — `&?`, `unique` — `&!`
  (on the type: `x : &*Int32 := 5;` or on the variable with an omitted type: `&* x := 5;`). The attribute
  `@[reftype("ptr"/"ref"/"rref")@]` applies only to native raw kinds.
- **Units of measure** — as a suffix (`timeout_ms`); acronyms — in a single case (`utf8`, not `UTF8`).
- Do not mix Latin and Cyrillic letters inside one identifier.

A name must be self-documenting: convey meaning, units and ownership. A comment explains *why*
(invariant, constraint, non-obvious decision), not *what* the code does.

### Name lookup {#name-lookup}
If an object name contains no [qualifier](/en/docs/syntax/naming/#sigil), it is *simple*.

When *TrustLang* encounters a *simple* object name without a qualifier,
the name lookup algorithm comes into play, which binds the *simple* name encountered in the program source text
to its declaration or the created object.

The lookup of *simple* names *without a qualifier* (*name lookup*, or search for the name of a function/variable) always occurs in a strictly defined order:
- first, the name is searched among macros
- in the case of a function call, static name resolution is performed upon [function overloading](/en/docs/types/funcs/#overload)
- then the name is searched among local objects before objects of the current file
- last, the search is performed among static objects with a gradual expansion of the search namespace from the current to the global one

Such a name resolution order always provides the ability to redefine
global/local objects or function argument names for already existing code without serious changes to it.

For example, for the name `name` in the namespace **`ns`**, the search occurs in the following order:
`@name` → `$name` → `ns::name` → `::ns::name` → `::name`,
and for the argument name `arg` only `@arg` is checked:
```python
    ns:: {
        name(arg="value");
    };
```

At the same time, there is always the ability to specify a concrete object regardless of the resolution algorithm of *simple* names.
It is enough to specify the [qualifier](/en/docs/syntax/naming/#sigil) in the object name explicitly.

For example, to refer to the global object **name** from the namespace **ns** of the example above, you must use the full object name `::ns::name`,
and the named argument *'**.** arg'* will not be replaced by the macro `@arg`, if such is defined:
```python
    ::ns::name(.arg="value");
```

### Extension of namespace search {#using}

To resolve *simple* names *without a qualifier* in several namespaces, the syntactic construct
`... = ns, ns::sub;` is used (without DSL); with [DSL](/en/docs/syntax/macros/) the keyword macro
`using namespace ns;` (C++ style; equivalent to `using namespace ns;`) is used. The target is a
**namespace path**, not a value/function and not a type: every short name of those namespaces
participates in the lookup. A type's static members are addressed in qualified form
(`MyStr::count`, `MyStr.count`) and are not part of the extended search.

A target may be module-qualified: `... = \lib::ns;` — the path is looked up in the export set
of that module (same-named namespaces of different modules do not merge).

Namespaces are listed in search order. The extended search is bound to the **current scope**
(block/function/file): paths accumulate, stay active until the end of that scope, and are not
cancelled by a separate statement — `... = _;` is an error. To limit the search earlier, use a
nested block. A qualified name (`ns::name`) is always available and does not depend on the
extended search. The namespace must exist: an unknown (misspelled) namespace is a compile error.
If several targets of ONE search scope contain the same short name, the **overload sets are merged**
(C++/D/Ada model): the call arguments select the overload. An error occurs only when the call is
genuinely ambiguous (identical or equally convertible signatures) or the name is not callable; an
explicit qualification (`\lib::ns::f(1)`) is always available.

### Forward declaration {#forward-declaration}

A forward declaration is a declaration **without a definition** (the name and type are
registered; there is no storage location or body). It is **not** an alias: all forms are
summarized in the table [Declaration, definition and alias](../operators/create/#declaration-vs-alias).
In the program text you can refer only to really existing (created) objects.
But for those cases when you need to refer to an object that is created in another file or will be created later,
you can make a forward declaration, in which the compiler registers the name and type of the object without actually creating it.

A forward declaration allows referring only to static objects (data types),
or local fields of a class, which the compiler does not know about yet but which will be defined later during compilation.

For a forward declaration, the full qualified name is used, which must
exactly match the object name at its subsequent creation.

For a forward declaration, the same syntax is used as for the real [creation](/en/docs/operators/create/) of an object,
only an ellipsis must be specified to the right of the creation operator.

The scope of a forward declaration corresponds to the scope of its placement,
not to the real scope of the object that will be created subsequently.

```python

    # Forward definition of a file variable
    # Applies to the whole file
    var_module:Int32 := ...;

    use_module():None := {
        return square(var_module);
    };

    square(arg:Int32):Int32 := {
        return $arg*$arg;
    }

    var_module:Int32 := 1;
```


### Argument names, special and system names {#args}
The notation of function argument names is very similar to accessing arguments in bash scripts,
where "**$1**" or "**$name**" is the ordinal number or the name of the corresponding argument.

The reserved name "**$0**" denotes the current object, and the name "**$$**" denotes the parent object.

> **Status:** `$0` is implemented: inside a method body it is bound to the receiver (`(*this)`);
> outside a method `$0` is invalid. The name `$$` is reserved for the parent object but is **not
> implemented** — in the current version this expression does not resolve.

With a leading colon, `:$` denotes the **static type of the current context**: inside a type body
(class/record — in a method or field) it is that very type. Outside a type body `:$` is a compile
error.
```python
:Point ::= :Class{
    clone():$ := { p:$ := $0; return p; };   # :$ == :Point
};
```

The form `:$0` denotes the **value of the runtime descriptor of the dynamic type of the current
object** (analogous to C++ `typeid(*this)`); the value type is the native `:TypeInfo`
(`trust::RuntimeTypeInfo`), and `==`/`!=` compare by type identity. It is available only inside a
method body; outside a method it is an error.
```python
:Base ::= :Class{
    kind():TypeInfo := { return :$0; };   # :$0 == typeid(*this)
};
```

All function arguments are collected in a single dictionary with the special name **$\***

The immutable virtual compiler variable "**$^**" contains the result of the last statement or code block.

> **Status:** implemented. `$^` is bound to the preceding statement of the same block:
> an expression statement — to a synthetic temporary, a declaration `x := ...` — to the value of `x`,
> a composite statement (`if`/`match`/`try`/block/loop) — to the tail value of every branch; a lambda
> body is a block of its own, and `$^` inside it is bound to the statements of that body.
> Branch values must be compatible, and every branch must end with an expression or transfer control
> (`return`/throw/`break`/`continue`): `if` requires an `else` branch, `match` requires a default
> branch (`[...]`), and a pre-condition loop requires an `else` branch (the zero-iteration path);
> a post-condition loop needs no such branch. `with` produces no value — `$^` after it is an error.
> The type of the synthetic temporary for a composite source is inferred by the general `x := _`
> rule — from the assignments in the branches; for a `try` without explicit `catch` a `catch (std::exception&)`
> branch is synthesized and the shared temporary has type `Any` — the tail value of the body or the caught
> exception.


### Immutable objects {#immutable}
TrustLang implements dynamic [immutability](https://en.wikipedia.org/wiki/Immutable_object).
This is a property of a lexical object, not a property of a data type, and means
that an object can become immutable not only at the moment of creation,
but also in the future during one of the assignments/mutations of the value.

To give an object the property of immutability (inability to change its value further in the program text),
the character '**^**' *caret* (roof/house) is used after the object name.

```python
    val := 0; # Create mutable variable
    val = 1; # Set new value 
    val^ = 2; # Set unchangeable value 
    val = 3; # Error  !!!
```

The immutability property of function arguments depends on the type of the function.
For [pure functions](/en/docs/types/funcs/#pure), arguments passed by reference (owning variables) are always immutable.
The mutability property of the remaining arguments is specified when defining the function on a common basis:

```python
    f( arg1^:Int32, arg2:Int32):None := {
        arg1 = 1;    # Error (arg1 - immutable)

        arg2 = 1;    # OK
        arg2^ = 2;    # OK - set immutable value
        arg2 = 3;    # Already error
    }
```
### Immutability of calls and attributes

The immutability attribute can also relate to function calls. Purity is set by declaration attributes (`@[func_pure@]`/`@[func_const@]`/`@[comptime@]`), and forced compile-time evaluation (`cube^(...)`) is **not implemented** in the current version — see [Functions](../types/funcs/) and [Status](../status/). Object attributes (including the real form `@[name(...)@]` before a declaration) are described in the section [Macros](macros/) and [Interaction with C/C++](../types/native/).

