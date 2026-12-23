---
title: Code hierarchy
tags: [syntax, namespaces, naming, modules]
description: Namespaces, modules and packages
weight: 40
---

## Namespaces

*TrustLang* supports namespaces; the separator, as in C++, is the double colon `::`.
A namespace can be specified both for an individual identifier and for a whole
[code block](concept/#block).

Unlike `namespace` in C++, namespaces in *TrustLang* serve not only to organize code into
logical groups and to avoid name conflicts: a name in which a namespace is explicitly specified refers
to **static** objects (memory for which is allocated at compile time).

A global name cannot be shadowed by a macro or a local variable during
[name lookup](naming/#name-lookup). To create a global (static)
variable, it is enough to write its name with the global qualifier `::var`. The namespace for
a code block is specified before the opening curly brace (`ns:: { ... };`).

```
::var := 0;    # global variable (not shadowed by a macro/local)

ns:: {          # namespace ns
    a:Int32 := 2;   # ns::a
    sub:: {         # nested namespace
        c:Int32 := 3;   # ns::sub::c
    };
};
```

**Imported names from a namespace require explicit qualification.** If a module exports declarations
inside `Sass:: { ... }`, another module refers to them after import as `Sass::Box` / `Sass::helper()`
— even inside its own `Sass:: { ... }` block (this keeps import unambiguous and does not mix
namespaces). On `unknown base type` / `undefined name` the compiler adds a note with a qualified
candidate.

```trust
\lib();                  # lib exports Sass:: { Box ::= :Class{...}; helper(): Int32 := ...; };
Sass:: {
    User ::= :Sass::Box { y: Int32 := 2; };
    run(): Int32 := { return Sass::helper(); };
};
```

## Modules and groups

*TrustLang* organizes source text into **files** grouped into **groups** (directories) and
**package archives**. The path separator is a backslash `\`; a dot is not used in this role.

**File** — a unit of source text (`.src`), AST, semantics, import and interface.
**Group** — a first-level directory in a project or package that groups files. A group is not an
AST/semantic unit and does not create its own namespace: it is a path and file affiliation.
**Package** — one `.trust` archive with a `trust.toml` manifest; a distribution unit. A package does
not contain importable nested packages: a `.trust` inside a package is an ordinary file/resource.
**Program** — the entry file; it may have no header.

Path components use only lowercase Latin letters, digits and `_`; `_` cannot start or end a
component. The restriction follows from the direct mapping of names onto the file system.

### File, group and import terminology {#module-terms}

- **File** — identified by its **logical path** (relative to the project or package root), not by the
  header and not by the absolute cache path. The header (if present) must match that path and the file
  name: this is package-composition control.
- **Group** — a directory grouping; not an AST/semantic unit. An import always targets a **file** or a
  **group of files**; a group cannot be imported as an object.
- **File import** — `path()`; **group import** — `dir-path()`: it expands to importing all `.src` files
  **directly** in the directory (non-recursive). A subdirectory needs its own `dir-path()`.
- **Header** — the first significant line `path;` (after BOM, shebang, `#` comments and `/* */`). The
  header is static: macro expansion is not applied; it is not part of the AST.
- **File interface** — exported identifiers and their declarations; it can be specified explicitly by
  a header block (see [File interface](#file-interface)). Masks define the set of VISIBLE names.
- **Source form** — a regular `.src`; **compiled form** — the same `.src` with bodies replaced by
  forward declarations and native imports.

### Path prefixes and the file header {#roots}

The prefix type is specified **only in the first position**; all subsequent separators are a single `\`.

| Prefix | First component | Example path | File header | Meaning |
|---|---|---|---|---|
| `\\` | file | `\\hello` | `\\hello;` | a file in the project root |
| `\\\\` | group | `\\\\util\\string` | `\\\\util\\string;` | a file in group `util` |
| `\\\\\\` | package | `\\\\\\tensor\\tensor` | `\\\\\\tensor\\tensor;` | a package root file |

The header **matches the file's logical path**: for a group subdirectory — `\\\\group\\dir\\file;`,
for a package group — `\\\\\\pkg\\group\\file;`.

The header is mandatory for imported files and for files of groups/packages. It is optional only for
**the root program** (`\file`); a program inside a group/package must have a header. Importing a
headerless file is an error.

### File interface {#file-interface}

The exported set of a file can be specified explicitly — by a block in the header:

```
\lib {
    f(x:Int32):Int32 := ...;      # declared here, defined in the body
    counter:Int32 := ...;         # the same for a variable
    :Point ::= :Struct{ x:Int32 := _; };   # public type — its full definition is here
};
```

Rules:

- the block is part of the **first significant construct** of the file (after the header path) and ends
  with `};`;
- the **export set of the file** (import masks and forward declarations) contains only the declarations
  of the block; the other top-level declarations are **not part of it**: they are not visible to the
  importer, are registered under a module-qualified key and are emitted into a C++ anonymous namespace
  (identically named private names of different files do not conflict). A type definition completing an
  interface forward is the owner's implementation: it is not published to the client;
- a **function/variable** declaration with `...` **must** be defined in the same file (otherwise it is
  a compile error); `...` means "forward declaration", `_` means "not initialized" (not used in the
  interface);
- a **type** declaration with `...` (forward) is an ordinary forward declaration: the name is
  exported, but no representation is visible at this point. A full type definition is given by a
  definition in the interface block (`:T ::= :Struct{...};`); then the client uses the type by value.
  A body definition behind an interface forward is the owner's implementation: it is not published
  to the client, so the type stays incomplete (`ptr`/`ref`/`weak`/`shared` only; owning
  `unique` and by-value use require the full type);
- **an incomplete type for the client is a forward in the export set**, not a separate marker. A full
  type definition directly in the interface block makes the type complete. An external C/C++ type is
  described by a native class forward (`T ::- %cpp_name { };` + `@[include@]`);
- **cross-module forward is deliberately absent:** a type's forward declaration and its definition
  live in ONE module (interface ↔ body of the same file); "declare in module A, define in B" is not
  supported (a declaration in the interface must be defined in that same file). Rationale —
  safety: a single definition owner ([fact.owner]), no ODR/C++-symbol divergence ([identity.two-domains]), fail-closed
  completeness check. Mutual recursion / interface-vs-implementation are realised within one
  module/package (one TU per package); a reference to a foreign type uses a non-owning reference
  (`ptr`/`ref`/`weak`/`shared`);
- namespace blocks (`ns:: { ... }`), attributes (`@[...@]`) and **load operators with parentheses**
  (`\lib(a, b);`) are allowed inside; such an import means **re-export**: the name set filtered by
  masks joins this file's export set (name ownership does not change; the file's header gets
  `#include`s of those modules' headers). Re-export is **transitive**: a facade may re-export names of
  another facade — the owner is still the original file. **Function aliases** (`f :- g;`, see
  [Function aliases](#func-alias)) are declared here as facade curation: the client sees the new name.
  A load/re-export operator is allowed **only at the top level** of the interface block; an import
  inside a nested namespace block (`ns:: { \lib(f); };`) is an error (qualified re-export semantics are
  not defined). Non-public blocks (`__::` — private, `_::`/`_{...}` — protected) are forbidden at any depth, and `\path;` without
  parentheses is not a load. Of macros, only those defined outside modules (DSL/keywords) are allowed: the interface must not
  depend on who imports the file, so a macro defined in a module (including one inherited from the
  importer) inside the interface block is a compilation error;
- the entry function (`@main`) and system names do not need to be listed;
- a file without a block exports all top-level declarations.

### Importing files and groups {#import}

- `\path()` imports one file; masks filter that file's exports.
- Parentheses are **mandatory**: a bare first significant line `\path;` is the file header (see above),
  not an import.
- `\\group()` / `\\group\dir()` import all `.src` files **directly** in the directory (non-recursive);
  a subdirectory needs its own `\\group\dir()`.
- `\\\pkg()` imports first-level groups (their direct `.src`) plus the package root `.src` files.
- The group order is lexicographic; an empty group is an error; group masks apply to the union of
  exports.
- If `dir.src` exists, `dir()` is a file import; otherwise, if directory `dir/` exists, it is a group
  import; if both exist, it is an ambiguity error. For an explicitly group path `\\dir()`, the file
  `dir.src` is not allowed: a directory is expected (otherwise — the “module directory expected” error).
- An import is **positional**: a name is visible only after the import operator (single-pass semantics —
  declaration before use). An import may appear in any block and applies to the current scope.
  Imports are not hoisted to the start of a block: place them before the first use of imported names.
- **A cyclic dependency between files is a compile error** (the diagnostic shows the import chain).
- **Import masks** are a comma-separated list; `*` matches any (possibly empty) sequence and `?` exactly
  one character. A mask containing `::` is matched against the fully qualified trust name (`ns::f`), a
  mask without `::` against the short name (`f`, `*`). An empty mask list means "all names". A name that
  matches no export produces the `-Wunmatched-mask` diagnostic (a warning by default; `-Wunmatched-mask=error`
  makes it an error), and an import that brings no name at all produces `-Wempty-import`;
  non-exported names are not part of the interface.
- **Group/package import masks apply to the site's combined export set:** a mask counts as matched if
  the name was found in at least one file of the group. `-Wunmatched-mask` is reported only for a mask
  that matched no file at all.

`@_MODULE_NAME_` is derived from the file's logical path: **the scope kind is part of the name** —
`m_` for a group file, `p_` for a package file; the `\` separator is encoded as `_`. For
**compound** paths the `_` character is additionally encoded as `__`
(`\\util\open_file` → `m_util_open__file`, `\\\tensor\math\matrix` → `p_tensor_math_matrix`), so
`\\a\b_c` (`m_a_b__c`) and `\\a_b\c` (`m_a__b_c`) are distinguishable, and the project path
`\\a\b` (`m_a_b`) does not collide with the package path `\\\a\b` (`p_a_b`). A single-component
name (a program stem or `\file`) is used as is; if two DIFFERENT paths produce the same derived
name, the compiler reports an error.

The encoded name is used as the base of the entry function name (`<enc>_main_`) and for the
module-unique suffix of internal (file-private) C++ names — structural consistency of build
artifacts. The program package header is named after the encoded root-module name (`<enc>.hppt`);
the stdlib package header is `stdlib.hppt`. The module name does
**not** enter the symbol ABI: an entity's C++ name comes only from its namespace path (`ns::f` →
`ns::f`, `MyStr.count` → `MyStr::count`), so a module is fully transparent relative to C++ (like a
translation unit). Isolation of same-named exports of different modules is the programmer's
responsibility via ordinary namespaces (`a:: { ... }`); without it, same-named definitions cause
`multiple definition` — the compiler diagnoses the collision before the linker. The entry function
(`<module>_main_`) and top-level `{% %}` embeds stay outside namespaces. A headerless root program
cannot be imported: nothing can reference its symbols.

### File loading principles {#module-loading}

- **One parse, one conversion:** a file AST is converted exactly once
  (`ModuleRegistry::m_bodyAst`); all import sites and the file `.cppt` use the same nodes.
- **One semantic run:** the file `.cppt` is a codegen projection of already analyzed facts.
- **Repeated import:** file loading is idempotent (the file is read and analyzed once).
  `duplicate-import` is an error only for the same file, the same scope and the same normalized masks;
  different masks or scopes are allowed. The severity is configurable (`-Wduplicate-import`, Error by
  default); one import site produces ONE message (including a group of files). Loading itself is not diagnosed.
- **Project file search:** `\`/`\\` are resolved from the project root (`--module-root`; the input
  file directory by default) and from additional `-I` roots in the given order. A file found in an `-I`
  root takes that root as its own scope: relative paths **inside it** are resolved from that root.
- **Package search:** `\\\pkg` is looked up in the importer's scope, `--package-path`,
  `TRUST_PACKAGE_PATH`, the built-in `share/trust` directory (`TRUST_RESOURCE_DIR` overrides it) and the
  current directory. If a package is found in several places as different archives/directories, this is
  an error, not "first match wins".
- **The build directory is not a search root** for project files or packages.
- **A file is not a namespace segment:** namespaces are explicit (`::`/`name::`); the file takes part
  in the identity of private names and in C++ linkage, but **declarations do not inherit the file
  name**.
- **Imports are not transitive:** names imported by a file do not enter its importer's scope.
  An import filters the VISIBILITY of names, not the analysis: function bodies of the imported file
  still see all their own declarations.
- **Duplicates:** inside one file always an error; same-named exports of different files coexist and
  the bare name becomes ambiguous (diagnostic at the use site); private names do not conflict;
  re-registering the same declaration of the same file is not a duplicate.

### Module definition and loading diagnostics {#module-diagnostics}

A module definition starts with the file's first significant construct — `<path>;` (no interface)
or `<path> { … };` (interface block). Loading is the operator `<path>(...)` (round brackets, like a
function call). The number of leading `\` selects the path kind (`\` file, `\\` group, `\\\`
package) and is the same in the header and in the loading operator; `\std();` loads the standard
library umbrella file.

| Situation | Diagnostic |
|---|---|
| Imported file has no header | `module file '…' has no module header; expected '<path>;' as the first significant line` |
| Header does not match the logical path | `module header '…' does not match path (expected '…')` |
| Invalid header name | `invalid module header '…'` |
| Path cannot be expressed relative to the scope root | `cannot compute module path relative to scope root '…'` |
| Header started but not terminated by `;` | `module header must end with ';'` |
| Header unterminated | `unterminated module header` |
| Invalid module name in the operator | `Module name - backslash, underscore, lowercase English letters or number!` |
| Loading resolved to no files | `Module '…' resolved to no files` |
| Group path in a qualified reference | `Module reference '…' must name one file: a group import cannot be used in a qualified name` |
| Reference to a not-yet-loaded module | `Module '…' is not loaded` |
| File/package not found (fatal) | `Module '…' not found: …` |
| Import cycle (fatal) | `Cyclic module dependency detected: …` |
| File path with a subpath / directory without `\\` | `file path cannot have subpaths; use a module path (two leading backslashes)` / `directory import requires a module path (two leading backslashes)` |

### File dependency output {#module-deps}

`trustc --emit-module-deps <input file>` prints the file dependency graph as make rules
(`<target>: <deps>`). Artifacts are aggregated **per package** (one TU per package): a rule for the
program package header (`<stem>.hppt`), a rule for the program's main TU (`<stem>.cppt`) and, when
stdlib modules are present, rules for the package header `stdlib.hppt` and the TU `stdlib.cppt`.
Dependencies are transitive: the package header aggregates the interfaces of the package's modules
and the TU their bodies, so an artifact depends on ALL compilation sources and headers as well as on
the used package archives (otherwise a change to a deep module's interface produces a stale build).
Paths are relative to the current directory; the output can be included in a Makefile.

### Compiled file form {#module-compiled}

The compiled form of a file is **the same source text** (`.src`) in which declaration bodies are
replaced by forward declarations (`f(...):Int32 := ...;`) and native imports
(`name(...) := %sym...;`). There is no separate loading path: the loader, parser, converter and
semantics treat it exactly like the source form. The generated package header publishes the C++
prototypes and type definitions (see [Package header](#module-header)); the import site contains only
the `#include` of that header (`@[include(\...\)@]`/`@[link(\...\)@]` are collected there as well).

Form limitations:

- generic functions/operators require a body (C++ `template`) and cannot be represented in
  declaration-only form: an exported generic without a body **and without a definition in the same
  module** is a Trust compile error (qualified name + C++ signature suffix are compared): the header
  must contain the body;
- native declarations must carry `@[include(\...\)@]`/`@[link(\...\)@]`, otherwise the importer's TU cannot be built;
- interface names must be qualified (`ns::Type`) so that they do not depend on imports.

A file without definitions (only declarations and native imports) does not get its own translation
unit: its interface is published by the package `.hppt` header. A separate package `.cppt` is
generated only when at least one module of the package carries out-of-line definitions (the header
is still generated — see below).

### Package header (`<enc>.hppt`) {#module-header}

The interfaces of a compilation's modules are aggregated **per package** (one TU per package): the
package header carries the **combined export set** of all the package's modules. The compilation
packages are `program` (the main module + user importable modules; header `<encoded root module
name>.hppt`, e.g. `<stem>.hppt`) and `stdlib` (standard library modules; header `stdlib.hppt`). Its
content is each module's export set (no automatic module namespace): declarations of exported types
(a forward or a full definition, as in the export set), function prototypes, `extern` variables; the
first line is `#pragma once`. Native declarations and the entry stay outside any wrapper (qualified
external name / global symbol). The header is self-contained (it compiles as a separate translation
unit); declaration positions for debugging and navigation stay in the package's `.cppt`.

- **The header publishes exactly the export set:** a forward in the interface stays a forward
  declaration (the client sees an incomplete type); a full definition in the interface is published
  in full. A body definition behind an interface forward does not go into the header — it is the
  owner's implementation (emitted in its `.cppt`).
- **Incomplete type:** the client may use `ptr`/`ref`/`weak`/`shared`; owning `unique` and
  by-value use require a complete type. The completeness check also applies to **type inference**
  (`h := make();`): completeness is determined from the callee declaration (its return type), not
  only from an explicit variable annotation.
- **The client includes the header:** at the import statement the generated C++ contains
  `#include "<pkg>.hppt"` (for a module from the same package the `#include` is suppressed — its
  declarations are already in that aggregated header); the package's own translation unit also starts
  with its package-header include and does not repeat published definitions. A cross-package
  reference is `#include "stdlib.hppt"`.
- **Re-export (facade):** an import inside the interface block (`\lib(a, b);`) publishes the owner's
  names; if the owner is in another package, an `#include` of the owner package's header is added to
  the package header. If the facade interface block has no declarations of its own, the header has no
  other declarations; otherwise the facade's own declarations are added next to the `#include`. Name
  ownership does not change — the definition and the C++ symbol stay with the owner. A namespace alias
  by area applies within the declaring module and is **not exported** to importers: re-export of
  namespace aliases is not planned — the consumer writes its own alias (`a :- ns::;`).
- **Generic/comptime free-function bodies go into the header:** an exported generic (`<T> f(...)`)
  and an `@[comptime@]` free function are published as definitions, so a client can instantiate/use
  them from another module; `.cppt` does not repeat those bodies. A reference from such a body to a
  `__::` helper is a Trust diagnostic (it cannot be expressed in the header).
- **Every** package of the compilation gets a header: the combined header carries the interface of
  EVERY module of the package, including declaration-only ones. The program package has a
  `<stem>.hppt` header even when it is a single main module.
- The dependency graph (`--emit-module-deps`) contains a rule for the package header too. Dependencies
  are **conservative**: the header rule refers to all sources, headers, and package archives of the
  compilation, not only the module's direct imports (otherwise an interface change in a deep module
  could produce a stale build).

No precompiled file form (a separate binary interface) is introduced: the programmatic interface is
defined in the module and is part of the language syntax, while the binary one is the C++ ABI delegated
to the backend. Where needed, a compiled file is represented as a native library with a stable name and
imported through the existing native declaration mechanism.

### Name aliases (`f :- g;`) {#func-alias}

The difference between a declaration, a forward declaration, a native binding and an alias is
summarized in the table [Declaration, definition and alias](../operators/create/#declaration-vs-alias):
`:=` **never** creates an alias.

An alias is a **new name for an existing function or value/constant** (facade curation): the client
works with a short name (`f`), while the implementation and the C++ symbol stay with the owning module.
The `:-` operator declares an alias in the file's interface block; in a file without an interface
block — in the body (where default-public applies):

```trust-lang
\facade {
    \lib(g);
    f :- g;
};
```

- For a function the alias binds the **target's overload set**: the signature is selected at the call
  site by the arguments, as for a regular overload; types and implementation belong to the target.
  For a value/constant the alias is a second name of the same storage: reads and writes are
  normalized to the target.
- No dedicated C++ function is emitted for the alias: the generated code prints the target's C++ name
  (`g(1)`). The file's header includes the target owner's header (umbrella `#include`).
- The alias name joins the file's export set (the client sees it short — `f`) if it is declared in the
  interface block or in a file **without** an interface block.
  In the body of a file **with** an interface block the alias, like any declaration outside the block,
  is file-private and invisible to importers.
- The right-hand side is the target NAME, introduced by an import of this file (`f :- g;` after
  `\lib(g)`); an unresolved name is an error. The signature form
  (`f(x:Int32):Int32 :- g;`) is not supported; types use `::-`, not `:-` (explicit diagnostic).
- The `alias` keyword is the same operation in `import … as …` style: `alias g as f;`
  (a name) and `alias T as :MyT;` (a second type name, see below); the kind is given by `:`
  on the new name.

### Type aliases (`:A ::- T;`) {#type-alias}

`::-` declares a **second name of an already existing type** — the same `TypeId` as the target (no
nominal type is created). It also works for a cross-module target:

```trust-lang
:MyInt ::- :Int32;
:MyPoint ::- Point;
```

The equivalent spelling through the `alias` keyword: `alias Point as :MyPoint;`.

No C++ type is emitted: annotations and constructor calls through the alias name are printed with
the target's name. A new nominal type is declared with `::=` (see
[Object creation](../../operators/create/)).

Implementation limits — see [Status](../status/).

### Name visibility {#visibility}

- **Top-level file declarations are exported** (public by default): a name's identity in the
  COMPILER includes the module (different modules are distinguishable), but the module does not
  enter the C++ symbol. **A module name is NOT a resolution prefix** (`\module::name` is
  forbidden): a name is introduced by import; a bare name after importing several modules with the
  same export is ambiguous — separate the exports with namespaces.
- **`_:: { ... }` / `_{ ... }` at file top level is protected**: visible to the current file and to
  files of the same project group or the same package; not exported to outside importers. In the
  current C++ backend it is emitted flat (module-level); Trust semantics enforces visibility.
- **`__:: { ... }` / `__{ ... }` at file top level is private**: visible only to the current file;
  emitted into a C++ anonymous namespace (internal linkage).
- **`:: { ... }` / `name:: { ... }`** are exported namespaces. Their declarations have static
  lifetime: after the block they are accessible with qualification (`name::f`), and `::` contents
  without qualification. In C++ they are emitted as namespaces with the same name; a call `name::f`
  becomes `name::f`. A module does NOT create an automatic namespace: same-named exports of
  different modules without a common namespace cause `multiple definition` (diagnosed by the
  compiler). **Beware of C symbols:** a top-level function named `round`, `abs`, `quote`, etc. is
  emitted into the global C++ namespace and may shadow `::round`/`::abs` (called by `std::` wrappers)
  without any diagnostic — up to infinite recursion. When porting code from a C++ `namespace N`, wrap
  declarations in an explicit `N:: { ... };` and call `N::round(...)`.
- **Same-named top-level native aliases (`Name ::- %Native { ... };`) in different modules**: the
  module is part of the name identity in the COMPILER, but NOT of the C++ name and NOT of the syntax
  (`\module::name` is forbidden), so declarations used together must be separated with explicit
  namespaces (`NsA:: { ... }` / `NsB:: { ... }`) or unique names (`FileCppString`/`PlugCppString`).
  The same bare name without a namespace is ambiguous at the use site (`ambiguous type name`,
  listing the exporting modules).
- Duplicates inside one file are always an error. Private names from different files do not
  conflict; same-named exports of different files collide unless placed in different namespaces.
- **The same markers select the inheritance access** in the parent class list
  (`:D ::= __::, :A, ::, :B{ }`): a marker is a standalone list element that applies to all
  subsequent bases until the next switch; the default is public for all types
  (private/protected only by an explicit marker). See [Classes](../types/class/#inheritance-access).
- **The same markers set the C++ access of methods and fields** in a class body
  (`__::;` / `_::;` / `::;`): a standalone member that applies to all subsequent members; the default is
  public. See [Classes](../types/class/#member-visibility).

### Alias and import limits {#alias-limits}

- **Imports are positional** (see above): an import is not hoisted to the start of a block, unlike
  in most languages; it applies to the current scope.
- **Namespace alias chains are supported:** the target of a namespace alias is a module namespace OR
  an already bound namespace alias (`a :- b::;` where `b` is an alias). The record stores the FINAL
  target, so the chain collapses immediately; a self-alias and re-binding the same prefix to a
  different target are rejected by the semantics. A name alias of a name alias is normalized to
  the final target.
- **Re-export of namespace aliases is not planned** (like negating masks): the consumer writes its own
  alias (`a :- ns::;`); the target must be resolved in a module.
- **No negating masks** (not planned): a mask only selects visible names (`*`, `?`); exclusion is
  expressed by an explicit name list or by the owner's export set.
- **Visibility granularity is three-level:** file (`__::`), group/package (`_::`), file export;
  there is no intermediate granularity (like `pub(in path)`).

## Packages {#package}

The package manifest — the only file with package information — is `trust.toml` in the root of the
directory (its presence is the package marker). The file format is TOML. The required field is
`name`; the full field list, their values and sections are in [Package parameters](#pack-params).

A package is always **single**: an archive does not contain importable nested packages. A `.trust`
inside a package is an ordinary file/resource, not a nested package. If a package needs another
package, it is resolved separately through search paths, not by recursive packing.

The `version` field is the **package's own semver**, not the compiler version; the versions do not
have to match (a `1.2.3` package can be built by any compiler). Version provenance and the toolchain
version are in the [Package parameters](#pack-params) table. Version, dependency and signature
resolution is the job of a separate package manager (`trust-pm`); the compiler reads sources and only
checks that declared packages are present.

Example manifest:

```toml
name = "demo"
description = "Demo package"
```

### Creating a package {#pack-create}

The compiler creates a package:

```
trustc --package <directory> [-o <file>.trust]
```

By default the whole directory tree is packed (sources `*.src`, C++ headers, other files, and
`*.trust` files as ordinary files — they do not become importable nested packages); build artifacts
(`.trust/`, `*.cppt`, `*.mapt`, `*.o`, `*.so`, `app`) are excluded.

If the package must not contain the whole tree (or files come from different directories), the
layout is described **in the manifest itself** with `[[layout.layers]]` tables:

```toml
name = "demo"

# Sources: the manifest directory, recursively; only *.src files are packed
[[layout.layers]]
source-dir = "."
archive-dir = "src"
patterns = ["*.src"]

# Headers: the inc subdirectory; they land in include/demo/ keeping their structure
[[layout.layers]]
source-dir = "inc"
archive-dir = "include/demo"
patterns = ["*.hpp"]
```

The following are errors (no fallback): a `source-dir` directory that does not exist, an absolute
`archive-dir` or one containing `..`, an empty/invalid `patterns` list, a layer that matches no
files, an explicitly empty `layout.layers` array, and two layers producing the same archive path.

A copy of the manifest with the `version` field (the package's authored version; the compiler
version as provenance when absent) and automatically added `[build]` (`formatVersion`, `toolchain` — compiler version, `created` — date/time) and
`[files]` (MD5 checksums for integrity control) tables is placed in the archive; the original
`trust.toml` is not modified. By default the archive is named `<name>.trust`.

### Provider artifacts {#pack-artifact}

A package may describe a **link contract** with a native library. It is not a file list but a set
of rules: how a logical library name becomes `-l`/`-L` and which include directories are required.
A package by itself **does not add link options** — linking appears only on actual use
(`@[link("...")@]` or `[[link.headers]]`).

```toml
name = "native_async"

[[layout.layers]]
patterns = ["*.src"]

[[layout.layers]]
source-dir = "include"
archive-dir = "include"
patterns = ["*.hpp"]

[[layout.layers]]
source-dir = "lib"
archive-dir = "lib"
patterns = ["*.cpp", "*.hpp"]

[[artifact]]
provides = ["native_async"]  # logical name for @[link("native_async")@]
kind = "source"              # source | package | toolchain | system
sources = ["lib/thread_pool.cpp", "lib/async_mutex.cpp"]
link-options = ["-pthread"]

# The artifact's OWN dependency: linked transitively whenever the artifact is.
[[artifact]]
provides = ["trust-runtime"]
kind = "toolchain"
libs = ["trust-runtime"]
requires = ["gmp"]

# Demand: a used header -> logical libraries.
[[link.headers]]
header = "trust/rational.hpp"
libs = ["trust-runtime"]
```

Required fields: `kind`, `provides`; for `source` — `sources`, for the other kinds — `libs`.
Optional: `link-options` (e.g. `-pthread`; for `source` they apply to both compilation and
linking), `capabilities` (e.g. `with-<feature>`; absence is diagnosed before linking) and `requires`
(logical libraries the artifact itself needs: they are linked transitively whenever the artifact
is; referring to the artifact's own `provides` is an error). Provider
headers always live in the package `include/` directory (added automatically); artifacts have no
separate include fields. A `provides` name must be unique among used packages; a collision is an
error.

`trust-runtime` and `gmp` are ordinary artifacts, just like `tensor`/`pthread`. In the
standard library package `trust-runtime` is declared as `kind="toolchain"` with
`requires = ["gmp"]`: the `trust-runtime.a` archive contains objects built against GMP, so `-lgmp`
is needed for **any** runtime link, not only when `BigInteger`/`Rational` are used. The
`[[link.headers]]` rules therefore list only `trust-runtime`, while `gmp` arrives via `requires`.
A program without runtime headers (a plain hello world) still does **not** link `trust-runtime`.

### Extracting a package {#pack-extract}

The compiler extracts a package:

```
trustc --extract <file>.trust [-o <directory>]
```

Archive entries are checked for escaping the destination directory (path traversal protection), and the
`trust.toml` manifest from the archive is parsed and validated. After extraction the content is verified
against the `[files]` table (MD5) if present. If `-o` is not given, extraction goes
into the `<name>/` subdirectory (name from the manifest) of the current directory.

### Viewing a package as a directory {#pack-view}

A `.trust` package is a regular gzip-compressed tar archive, so its contents can be opened with any
archiver (`tar`, 7-Zip, ark, etc.). In the Midnight Commander file manager the archive can be opened as
a directory right in a panel by adding a rule to the extension file `~/.config/mc/mc.ext.ini` (it is
created by copying the system-wide `/etc/mc/mc.ext.ini` via `F9` → Command → Edit extension file):

```ini
[trust]
Shell=.trust
ShellIgnoreCase=true
Include=tar.gz
```

After saving the file (or restarting mc), pressing Enter on a `<name>.trust` file enters the archive as
a directory. The `Include=tar.gz` section reuses mc's built-in tar handling; the `.trust` rule must be
placed above the `[gzip]` section (sections are matched top to bottom).

### Loading a package during compilation {#pack-use}

The compiler loads sources not only from individual `*.src` files but also from `.trust` packages.
A package is addressed with the `\\\` prefix: `\\\pkg\file` is a package root file, and
`\\\pkg\group\file` is a file of a package group. The compiler unpacks the package into the
temporary build directory (`<build-dir>/packages/<name>-<md5(archive)[0..12]>/`), not into the package's
source tree, and loads files from there as ordinary sources. Inside a package, `\`/`\\` paths are
resolved from the **package root** (`module-root` of the manifest), not from the project; another
package is addressed as `\\\other\...`.

The package search order is described in [File loading principles](#module-loading). If a package is
found in several roots as different archives, this is an error, not "first match wins".

If a package declares `[[artifact]]`, its include directories are added to the build while link
options are added **only on demand** (`@[link("...")@]` on a used declaration or `[[link.headers]]`
for a used header). Extracting a package alone never adds link options.

All files of the package are available to the compiler: the unpacked package directory and its
`include/` subdirectory are added to the header search paths when building the generated C++
(`-Ipackages/<name>` and `-Ipackages/<name>/include`). Therefore C++ headers of a package should
be placed in `include/`: they are included via `@[include("header.hpp")@]` /
`#include <header.hpp>` without copying them into the build directory.

When a package is created, a `[files]` table with MD5 checksums of every file (except `trust.toml`
itself) is added to the manifest copy. During extraction the compiler verifies the content against
`[files]`: a mismatch, a missing file, or an extra file is an error; a missing `[files]` table itself
(no integrity data) is an error too. This is integrity control
(protection against corruption and tampering), not publisher signature verification — package signing
and version resolution are outside the compiler (a separate package manager).

### Package parameters {#pack-params}

| Parameter / option | Location | Purpose |
|---|---|---|
| `name` | `trust.toml` | required package name (lowercase letters, digits, `_`) |
| `description`, `authors`, `license` | `trust.toml` | optional informational metadata |
| `version` | `trust.toml` (optional) | package semver; the packager keeps the authored version (fills in the compiler version as provenance when absent); the toolchain version lives in `[build].toolchain` |
| `module-root` | `trust.toml` | root for package file headers; **default: the archive root** |
| `dependencies` | `trust.toml` | logical names of packages needed for loading; the compiler checks their presence on the search paths |
| `source-dir` | `[[layout.layers]]` | source dir relative to the manifest, walked **recursively**; default `.` |
| `archive-dir` | `[[layout.layers]]` | directory inside the archive; the file path relative to `source-dir` is preserved; default `.` |
| `patterns` | `[[layout.layers]]` | required list of file-name glob masks (e.g. `["*.src"]`); unmatched files are not packed |
| `kind` | `[[artifact]]` | required: `source` (sources in the package → `libtrust_third_party.a`; `libs` forbidden), `package` (files in the package; `libs` are relative paths), `toolchain` (next to `trustc`, `lib/`, `../lib/`, `LD_LIBRARY_PATH`; `libs` are `-l<name>`), `system` (`-l<name>`, resolved by the linker) |
| `provides` | `[[artifact]]` | required list of logical library names (for `@[link("...")@]`/`[[link.headers]]`) |
| `sources` | `[[artifact]]` | required for `kind="source"`: package-relative `.cpp` paths |
| `libs` | `[[artifact]]` | required for `package`/`toolchain`/`system`: package-relative paths or `-l` names |
| `link-options` | `[[artifact]]` | optional flags; for `source` they apply to both compilation and linking (`-pthread`) |
| `capabilities` | `[[artifact]]` | optional toolchain capability requirements (e.g. `with-<feature>`) |
| `header`, `libs` | `[[link.headers]]` | required: used header → logical libraries (demand-driven linking) |
| `[build]`, `[files]` | archive `trust.toml` | generated by the packager: provenance and MD5 integrity |
| `trustc --package <dir> [-o <file>.trust]` | CLI | create a package from a directory |
| `trustc --extract <file>.trust [-o <dir>]` | CLI | extract and verify a package |
| `TRUST_RESOURCE_DIR` | env | override the `share/trust` root for `\\\pkg` |
| `TRUST_PACKAGE_PATH` | env | extra search directories for `\\\pkg` (`:`) |

