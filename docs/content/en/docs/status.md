---
title: Status and plans
weight: 90
tags: [overview, development, verification]
---

## Implemented in the current version (0.6.0)

- [x] The [syntax concept](/en/docs/syntax/concept/) has been developed
- [x] The [macro syntax](/en/docs/syntax/macros/) has been defined
- [x] Documentation comments of declarations and record fields (`/** */`, `/**< ... */`, `##`, `##<`, `///`, `///<`) — [Comments](/en/docs/syntax/comments/)
- [x] Logical operators `!`, `&&`, `||` with `Bool` operands
- [x] Optional values: `x? : T`, `x? := expr`, `x? := _`, optional fields/parameters; the equivalent
  explicit `@[optional@]` form; explicit `:Optional<T>` type (mapped to `std::optional<T>`; nesting only
  explicitly); other positions of the attribute are an error
- [ ] Documentation comments of function parameters are not supported
- [x] Parser and literals for [basic data types](/en/docs/types/)
- [x] The concept of [language guarantees](/en/docs/safety/) has been formulated
- [x] The [playground](/en/docs/sandbox/) for testing examples has been developed
- [x] Generic functions and templated native imports (`<T>`, type inference); type packs (`<T...>`, `xs: T...`) for functions and user-defined native class templates
- [x] Generic METHODS: static (`@::name`) and instance (`.name`) — type-argument deduction is the same as for free generic functions; a static member's C++ name is not mangled (`Cls::name<T...>(...)`)
- [x] Pseudo-variable `$^` (the result of the last statement/block, including the tail of
  `if`/`match`/`try`/loop branches; `try` without explicit `catch` and lambda bodies) — [Object naming](/en/docs/syntax/naming/)
- [x] System name `$0` (the current object inside a method body)
- [ ] System name `$$` (the parent object) — reserved, not implemented
- [x] A second name of an existing type (`:A ::- T;`): a semantic synonym (one `TypeId`), unlike `::=` (a new nominal type)
- [x] Coroutines (`@[coroutine@]`, explicit frame type `AsyncTask<T>`/`AsyncGenerator<T>`/`SyncGenerator<T>`,
  `co_await` as an expression, `when_all`/`when_any`) and awaitable types (`@[awaitable@]`, the builtin
  `Awaitable`); task cancellation — `OperationCancelled` — [Multithreading and asynchrony](/en/docs/safety/concurrency/)

## Files, groups and packages

- [x] Files, groups and packages: file import (`\path(...)`) and group import (`\\group()`, `\\group\dir()`),
  first-level group import of a package (`\\\pkg()`), import masks (glob visibility filter)
- [x] File header (`\path;`), matching against the logical path, project and package search roots
- [x] Qualified name of an entity is a programmer namespace (`ns::name`, call/value/type); an import
  brings the owner's names into the current scope; a qualified name is not shadowed by a local one;
  the module is NOT a name prefix (the `\path::name` reference form is removed)
- [x] `.trust` packages: `trust.toml` manifest, `[[layout.layers]]` layout, `[[artifact]]` artifacts,
  demand-driven linking `[[link.headers]]`, `[files]` integrity (MD5)
- [x] Package dependency declarations (`dependencies`): at load time the compiler checks that the
  required package is present on the search paths (a clear diagnostic instead of a late
  `module not found`). Version resolution and signing are the job of the external `trust-pm`
  manager, not of the compiler
- [x] File binary interface — by design: the programmatic interface is defined in the module (part of
  the syntax), the binary one is the C++ ABI (delegated to the backend); the language introduces no
  separate binary file interface
- [x] Module header (`.hpp`): the file's export set (without an automatic module namespace),
  a self-contained TU; also generated for declaration-only files (which have no `.cppt`); a rule in
  `--emit-module-deps`; the client TU includes the header (`#include "<enc>.hpp"`)
- [x] Bodies of exported **generic** functions and `@[constexpr@]` free functions are published in
  the header: a client instantiates/uses them from another module; `.cppt` does not repeat them;
  a reference to `__::` from such a body is a Trust diagnostic

- [x] The export set determines the visible type: a forward in the interface → the client sees an
  incomplete type; a full definition in the interface → the client uses the type by value
- [x] A type definition in the body behind an interface forward is the owner's implementation: it is
  not published to the client and is emitted in the owner's TU (the file gets its own `.cppt`)
- [x] Scope visibility: `__::` — private (file only), `_::` — protected (files of the same group/package); public — file export.
- [x] File interface (`\path { ... };`): declarations outside the block are **file-private**
  (module-qualified registration key, C++ anonymous namespace)
- [x] Set re-export (`\lib(a, b);` inside the interface block): the names join the facade's export
  set without modifying the original declarations; the facade header is an umbrella (`#include` of
  the owner headers), and the client sees the names both short and via the facade qualification;
  re-export is transitive (a chain of facades)
- [x] C++ names of entities come from programmer namespaces (`ns::`); the module does not enter the
  C++ symbol (the ABI is transparent w.r.t. C++). Same-named DEFINITIONS of different modules in one
  namespace — a collision diagnosed before the linker
- [x] Name aliases (`f :- name;` / `f :- ns::name;`): functions and values/constants; the alias
  name joins the file's export set and binds the target's overload set/storage; no C++ entity is
  emitted (calls/reads use the target's C++ name); the file header includes the owner's header
- [x] Type aliases (`:A ::- T;` / `:A ::- ns::T;`): a second name of the same `TypeId`; the C++
  type name is the target's name
- [x] Namespace aliases by area (`a :- ns::;`): the target is a visible namespace area (module
  qualification is not required); the binding is expanded during name lookup, creates no C++ entity,
  and is not exported to importers (a warning is emitted inside an interface block; re-export of
  namespace aliases is not planned — the consumer writes its own alias). An ambiguous
  area (the name exists in several modules) — deferred resolution: the name is resolved by the
  ordinary lookup
- [x] Namespace alias chains: the target is a module namespace area OR an already bound
  namespace alias (`a :- b::;` where `b` is an alias) — see
  [Alias and import limits](syntax/hierarchy/#alias-limits)
- [x] Negating import masks (`!name`) — not planned: a mask only selects visible names;
  exclusion is expressed by an explicit name list or by the owner's export set
- [x] Extended name lookup (`... = ns, ns::sub;`): scope-bound, overload sets
  merge, no cancellation statement (`... = _;` is an error)
- [~] Full-fledged OOP: virtual methods `@[virtual]`/`@[override]` and user constructors/destructors are implemented; static members are not implemented; basic `:Struct`/`:Class` are implemented, see [Classes](types/class/)
