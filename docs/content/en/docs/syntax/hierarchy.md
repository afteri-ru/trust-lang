---
title: Code hierarchy
tags: [syntax, namespaces, naming, modules]
description: Namespaces, modules and packages
weight: 40
---

Source files are grouped logically by the file structure, while name collisions are avoided with
namespaces, which do not depend on where they are declared/placed (namespaces from different modules are merged).

## Namespaces {#namespaces}

The namespace separator is `::`, as in C++. A namespace is set for a single name or for a code block:

```trust
::var := 0;          # global (static) variable

ns:: {
    a:Int32 := 2;    # ns::a
    sub:: { c:Int32 := 3; };   # ns::sub::c
};
```

## Modules and packages {#modules}

TrustLang code is assembled from familiar levels: sources, libraries and applications.

- A **module** (`*.src`) is the unit of source text, import and interface.
- The path separator is the backslash `\`; path components are lowercase Latin letters,
  digits and `_`.
- The first meaningful line of a module file is the module *header* with a logical path (`\\lib;` for the file `lib.src`;
  a single `\` is a program file name, not an importable module). The header must match the file path.
- A **package** (`*.trust`) is the name of a directory that contains the manifest file `trust.toml`.
  A package is a portable set (archive) of `*.src` sources and C++ header files as a distribution unit.

A module is connected by the import `\\module();` or `\\dir\module();`.
A package is connected by the import `\\\pkg();` — the package marker is three backslashes before the name;
a package module includes the package name: `\\\pkg\dir\module();`. A directory is not an import unit
by itself (the language units are a module and a package).

| Item | Purpose |
|---|---|
| `*.src` | source text (import unit — a module) |
| `*.trust` | source package: `*.src` files and/or nested packages |
| `*.hppt` | generated C++ module header (interface for C++) |
| `*.cppt` | generated C++ implementation (do not edit by hand) |
| `*.a` / `*.so` | library with the ordinary C++ ABI |
| application | final executable |

All modules belonging to one package are compiled as a single Translation Unit (C++ is generated as one `.cppt` file).
An application or a library (all of its modules) is a Translation Unit as well.

## Module interface {#module-interface}

The module interface is the set of identifiers available for use in other modules.
The module interface is almost a complete analogue of a `.h`/`.hpp` file in C++, and it can be set explicitly in the header:

```trust
\\lib {
    f(x:Int32):Int32 := ...;      # declared here, defined in the file body
    :Point ::= :Struct{ x:Int32 := _; };   # public type
};
```

- If a module interface is declared, only the declarations from the block belong to it, and all other declarations of the file are private.
- A forward declaration of a function/variable must be defined in the current module.
- Inside the module interface you can declare namespaces and **re-export** with parentheses:
  `\\lib(a, b);` — the owner's names become available for use.
- If no interface block is given, all top-level declarations of the module are exported.

## Name visibility {#visibility}

Name visibility can be controlled inside a module and a package.

| Where | Visibility |
|---|---|
| file export / block `\path { ... };` | visible to all consumers |
| `_:: { ... }` | protected: modules of the same scope (project/package) |
| `__:: { ... }` | private: only this module |

## Import {#import}

```trust

ame;                # program file (not an importable module)
\\module();           # import a module at the scope-root
\\dir\module();       # import a module in a subdirectory
\\\pkg();             # the whole package: root and first-level directory modules
\\\pkg\module();      # a package module (the module name includes the package name)
```

- Import is **positional**: a name is available only after the import statement in the current scope.
- A cyclic dependency of files is a compilation error.
- A limited set of identifiers can be imported by **mask**, i.e. a filter of visible names can be set:
`\\lib(a, b*);` — where `?` is one character and `*` is any sequence of characters.
  An empty list imports all names.
  - Import is not transitive: imported names are not passed on automatically.

Example:

```trust
\\lib();
\\math\utils(box, *ring);
```

## Aliases {#func-alias}

- **Name alias** (`:-`) — a new name for an existing function or value:
  ```trust
  \facade {
      \lib(g);
      f :- g;          # facade: the client calls f, the implementation stays with g
  };
  ```
- **Type alias** (`::-`) — a second name of the same type (the same TypeId):
  ```trust
  :A ::- :Int32;       # A — another name for Int32
  :B ::= :Int32;       # B — a new nominal type
  ```

- **Namespace alias** (`a :- ns::;`) — shorthand for a namespace: `a::name`.
- A type alias creates no new entity in C++: the target name is used.
