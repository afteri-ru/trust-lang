---
title: Code hierarchy
tags: [syntax, namespaces, naming, modules]
description: Namespaces, modules and packages
weight: 40
---

## Namespaces

The namespace separator is `::`, as in C++. A namespace is set for a single name or for a code block:

```trust
::var := 0;          # a global (static) variable

ns:: {
    a:Int32 := 2;    # ns::a
    sub:: { c:Int32 := 3; };   # ns::sub::c
};
```

A name with an explicit namespace refers to a static object and is not shadowed by a local variable
or macro. Names imported from a namespace require explicit qualification:

```trust
\lib();                 # lib exports Sass:: { helper: Int32 := ...; };
Sass:: {
    run: Int32 := { return Sass::helper; };
};
```

## Files, groups and packages

- A **file** (`*.src`) is the unit of source text, import and interface.
- A **group** is a directory of files; importing a group takes all `.src` files directly in the
  directory (non-recursive).
- A **package** (`*.trust`) is a portable set of files with a manifest (see [Packages](#package)).
- The path separator is backslash `\`; path components use lowercase Latin letters, digits and `_`.
- The first significant line of a file is its **header** with the logical path (`\lib;` for
  `lib.src`). The header must match the file path and is not an import.

## Import {#import}

```trust
\file();              # import a file (parentheses are required)
\\group();            # import all .src files in the group directory
\\group\dir();        # import the dir directory
\\\pkg();             # first-level groups and root files of the package
\\\pkg\dir();         # a directory inside the package
```

- Import is **positional**: the name is visible only after the import statement in the current scope.
- A cyclic file dependency is a compile-time error.
- **Masks** filter visible names: `\lib(a, b*);` — `*` matches any sequence, `?` matches one character;
  a mask with `::` is compared with the full name (`ns::f`), without `::` — with the short name.
  An empty mask list means all names. A mask that matches nothing is diagnosed.
- Import is not transitive: imported names are not passed further automatically.

Example:

```trust
\lib();
\\math\utils(box, *ring);
```

## File interface {#file-interface}

The exported set of a file can be declared by a block in its header:

```trust
\lib {
    f(x:Int32):Int32 := ...;      # declared here, defined in the file body
    :Point ::= :Struct{ x:Int32 := _; };   # a public type
};
```

- Only declarations from the block are exported; other declarations of the file stay private.
- A function/variable declaration with `...` must be defined in the same file.
- A type with `...` (forward) is exported incomplete; a full type definition in the interface block
  makes the type usable by value.
- The block may contain namespaces and **re-exports** of an import with parentheses:
  `\lib(a, b);` — names of the owner become visible through the facade without changing ownership.
- Without an interface block, all top-level declarations of the file are exported.

## Visibility {#visibility}

| Where | Visibility |
|---|---|
| file export / block `\path { ... };` | visible to importers |
| `_:: { ... }` | protected: the file and files of the same group/package |
| `__:: { ... }` | private: this file only |

`:: { ... }` and `name:: { ... }` are exported namespace areas with static lifetime.
Same-named exports of different modules are separated by namespaces; a module does not create a
namespace by itself.

## Aliases {#func-alias}

- **Name alias** (`:-`) — a new name for an existing function or value:
  ```trust
  \facade {
      \lib(g);
      f :- g;          # facade: the client calls f, the implementation stays at g
  };
  ```
- **Type alias** (`::-`) — a second name for the same type (not a new nominal type):
  ```trust
  :A ::- :Int32;       # A is another name for Int32
  :B ::= :Int32;       # B is a new nominal type
  ```
- **Namespace alias** (`a :- ns::;`) — shorthand for a namespace: `a::name`.
- A type alias creates no new C++ entity: the target name is used.

## Packages {#package}

A `*.trust` package contains `*.src` sources, headers and a `trust.toml` manifest.
Minimal manifest:

```toml
[package]
name = "demo/lib"
version = "1.0.0"
```

A package is imported as `\\\pkg();` and ships with dependency metadata
(see [Package manager](../pm/)).
