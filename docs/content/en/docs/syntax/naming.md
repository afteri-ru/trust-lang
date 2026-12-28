---
title: Naming objects
tags: [syntax, naming]
description: Naming rules for variables, functions and data types
weight: 20
---

Object names and data type names may consist of letters, digits and underscores in any combination, provided the first character of a name is not a digit.

A name cannot consist of a single underscore, since that is a special term used for service purposes.

To avoid name collisions, [namespaces](/en/docs/syntax/hierarchy/) are used,
while source files are grouped logically by the [code file structure](/en/docs/syntax/hierarchy/).

An identifier name may contain one or more special characters — qualifiers
(or [sigils](https://en.wikipedia.org/wiki/Sigil_(computer_programming))), each with a fixed meaning.

### Name qualifiers {#sigil}

- '**@**' — the *at* prefix is used to denote a [macro](/en/docs/syntax/macros/) name,
        which is processed by the preprocessor before the source text is parsed.
        Macros are written with `@` (`@main`, `@printf`, `@myMacro`, …). Keyword macros from the
        `keywords` list (`true`, `false`, `finally`, `if`, `while`, …) are written **without** `@`.
- '**$**' — the dollar sign at the beginning of a name — is a **local (temporary) variable**: `$x := expr;`. The lifetime of
        such a name is [limited by the language semantics](/en/docs/safety/memory/#rules) (local scope).
- '**::**' — the double colon separates [namespaces](/en/docs/syntax/hierarchy/)
        and marks a *static* object whose value survives leaving the current scope.
        If a name starts with '**::**', its scope is global and it is available from other files of the program.
- '**.**' — the *dot* sigil: the name `.name` denotes a field/method name or a named argument/element label (`.arg=value`, `.arg:Type`).
- '**\\**' — the *backslash* at the beginning of a name denotes a path (program file, module, package):
        `\name` — a program file, `\\module` — a module, `\\dir\module` — a module in a subdirectory,
        `\\\pkg\...` — a package/package module;
        The separator between several names/directories is a single `\`. See [packages and modules](/en/docs/syntax/hierarchy/).
- '**:**' — the colon at the beginning of a term denotes a [type](/en/docs/types/) name or a [class](/en/docs/types/class/) constructor,
    which is always *static*.
- '**%**' — the *percent sign* denotes a [native C++ name](/en/docs/types/native/),
    usually the **RHS target** of a native binding in a declaration, for example `name := %cpp...;`

### Name resolution (name lookup) {#name-lookup}

If an object name contains no [qualifier](/en/docs/syntax/naming/#sigil), it is *simple*.

When *TrustLang* encounters a *simple* object name without a qualifier,
name resolution (name lookup) comes into play, binding the *simple* name found in the source text
to its declaration or to the created object.

Resolution of *simple* names *without a qualifier* (*name lookup*, or searching for a function/variable name) always happens in a strictly defined order:
- first of all the name is searched among macros;
- in the case of a function call, static name resolution is performed on [function overloading](/en/docs/types/funcs/#cpp-interop);
- then the name is searched among local objects, up to the objects of the current file;
- last of all the search runs among static objects, gradually extending the namespace of the search area from the current one to the global one.

This resolution order always allows overriding global/local objects or function argument names for existing code without major changes to it.

For example, for the name `name` in the namespace **`ns`** the search goes in the following order:
`@name` → `$name` → `ns::name` → `::ns::name` → `::name`,
and for the argument name `arg` only `@arg` is checked:

```trust
    ns:: {
        name(arg="value");
    };
```

At the same time, it is always possible to point to a specific object regardless of the *simple*-name resolution algorithm:
just give an explicit [qualifier](/en/docs/syntax/naming/#sigil) in the object name.

For example, to reach the global object **name** from the namespace **ns** in the example above, the full name `::ns::name` is needed,
and the named argument *'**.** arg'* will not be replaced by the macro `@arg` even if it is defined:

```trust
    ::ns::name(.arg="value");
```

### Namespace search extension {#using}

To resolve *simple* names *without a qualifier* in several namespaces, the
syntactic construct `... = ns, ns::sub;` is used (without DSL), and with
[DSL](/en/docs/syntax/macros/) — a C++-style macro `using namespace ns;`.

Namespaces are listed in search order. The extended search is bound to the **current
scope** (block/function/file): the paths accumulate and act until the end of the scope.

A namespace name to search in must exist: an unknown (mistyped) namespace is a
compilation error. If several targets in ONE search area contain the same short name,
**overload sets are merged** (the C++/D/Ada model): selection is by call arguments.

### Forward declaration {#forward-declaration}

A forward declaration is a declaration **without a definition**.

A forward declaration uses the fully qualified name, which must
exactly match the object name at its later creation.

A forward declaration uses the same syntax as the actual [creation](/en/docs/operators/create/) of an object,
only an ellipsis must be given to the right of the creation operator.

The scope of a forward declaration corresponds to the scope of its placement,
not to the actual scope and lifetime of the object that will be created later.

```trust

    # Forward declaration of a file variable
    # Valid for the whole file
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

Argument names in functions resemble argument references in bash scripts,
where "**$1**" or "**$name**" is the ordinal number or the name of the corresponding argument.

The reserved name "**$0**" (`*this`) denotes the current object.

With a leading colon, `:$` denotes the **static type of the current context**: inside the body of a type
(class/record — in a method or field) it is that very type.

```trust
:Point ::= :Class{
    clone():$ := { p:$ := $0; return p; };   # :$ == :Point
};
```

The form `:$0` denotes the **runtime dynamic type descriptor value of the current object**
(an analogue of C++ `typeid(*this)`);

```trust
:Base ::= :Class{
    kind():TypeInfo := { return :$0; };   # :$0 == typeid(*this)
};
```

All function arguments are collected in a single dictionary with the special name **$\***.

The immutable compiler virtual variable "**$^**" holds the result of the last statement or code block.

### Immutable objects {#immutable}

TrustLang implements dynamic [immutability](https://en.wikipedia.org/wiki/Immutable_object).
It is not only a property of a data type, but also a property of a lexical object,
i.e. an object can become immutable not only at definition time,
but also later, at one of the assignment/modification operations.

To make an object immutable (unable to change its value later in the program text),
the symbol '**^**' *caret* is used after the object name.

```trust
    val := 0; # Create mutable variable
    val = 1; # Set new value 
    val^ = 2; # Set unchangeable value 
    val = 3; # Error  !!!
```

### Naming conventions (recommendations) {#conventions}

The recommended naming style. It is not syntactically mandatory and is checked by the optional
`-Wnaming` option (off by default; when enabled — all categories at `warning` level).

- **Classes, structures, types** — `PascalCase`: `TokenStream`, `Point`.
- **Namespaces and modules** — lowercase: `trust::parser`, `ns::sub` (a module name — lowercase
  Latin letters, digits and `_`).
- **Template definitions** (instantiated into concrete types) — the `T` prefix: `TBigInteger`, `TRational`;
  a concrete instance type — without `T`: `BigInteger`, `Rational`.
- **Functions and methods** — `camelCase`, the name contains a verb: `parseToken`, `getAsInteger`.
- **Local variables** — the `$` sigil (a temporary name) and `snake_case`: `$token_count`.
- **Class fields** — `snake_case` (`token_list`).
- **Constants** — `kPascalCase` (`kMaxTokens`).
- **Enumeration values** — `PascalCase` (`Integer`, `Circle`).
- **Predicates and boolean values** — the `is`/`has` prefix: `isZero`, `hasField`.
- **Macros** — the `@` sigil, except keyword macros from the `keywords` list, which are written without
  `@`; a macro name is `camelCase` (`@myMacro`), constant macros are `@ALL_CAPS` (`@BUFFER_SIZE`).
- **Operators** are declared with a literal in back quotes — `` `==` ``, `` `[]` ``, `` `` ``, 
    which is converted into a reserved name (`_eq_`, `_getitem_`, `_call_`).
- **Algorithmic constructs** are written with DSL keywords (`if`, `while`, `match`, …) rather than the
  base symbolic form.
- **Smart pointers (ownership)** are given by markers: `shared` — `&*`, `weak` — `&?`, `unique` — `&!`
  (on the type: `x : &*Int32 := 5;`, or on the variable when the type is omitted: `&* x := 5;`).
- Do not mix Latin and Cyrillic letters in one identifier.
- A name must be self-describing: convey meaning, units and ownership. A comment explains
  "why" (an invariant, a constraint, a non-obvious decision), not "what" the code does.
