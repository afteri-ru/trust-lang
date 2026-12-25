---
title: Status and plans
weight: 90
tags: [overview, development, verification]
---

## Implemented in the current version (0.7.0)

- [x] The [syntax concept](/en/docs/syntax/concept/) has been developed
- [x] Methods and free functions: `x.f(y)` — only type members and extensions in the type's namespace
  area (`Class:: { ... }`, including built-in types); explicit member replacement `@[supersede@]`;
  free functions are not dot-callable (`f(x, y)`); explicit method form `X::m(x, y)`; closed runtime
  selection for `:Variant` and type-set values — [Class extension](types/class/#class-extension)
- [x] The [macro syntax](/en/docs/syntax/macros/) has been defined
- [x] Documentation comments of declarations and record fields (`/** */`, `/**< ... */`, `##`, `##<`, `///`, `///<`) — [Comments](/en/docs/syntax/comments/)
- [x] Logical operators `!`, `&&`, `||` with `Bool` operands
- [x] Dynamic cast `~>` (nominal): a statically known subtype — `static_cast` (check elided);
  `:Any` — runtime subtype check + typed extraction, failure — `Error`; `~>?`
  (safe) — `Optional<T>` (value or `_`)
- [x] Exact cast `~~>` (the exact type, not a subtype): identity — `static_cast`, downcast via `ptr`/ref —
  runtime `typeid`-identity, `:Any` — exact trust-tag; failure — `Error`; `~~>?` (safe) — `Optional<T>`.
  Keyword forms `as_exact`/`as_exact?`; not a `match` operator (an action, not a predicate)
- [x] Optional values: `x? : T`, `x? := expr`, `x? := _`, optional fields/parameters; the equivalent
  explicit `@[optional@]` form; explicit `:Optional<T>` type (mapped to `std::optional<T>`; nesting only
  explicitly); other positions of the attribute are an error
- [ ] Documentation comments of function parameters are not supported
- [x] Parser and literals for [basic data types](/en/docs/types/)
- [x] The concept of [language guarantees](/en/docs/safety/) has been formulated
- [x] The [playground](/en/docs/sandbox/) for testing examples has been developed
- [x] Generic functions and templated native imports (`<T>`, type inference); type packs (`<T...>`, `xs: T...`) for functions and user-defined native class templates
- [x] Generic METHODS: static (`@::name`) and instance (`.name`) — type-argument deduction is the same as for free generic functions; a static member's C++ name is not mangled (`Cls::name<T...>(...)`)
- [x] Generic OPERATORS with their own type parameters (member and free; a free form requires a user-defined bound): template-aware resolution, C++ `requires` from the bound, type-argument deduction from the operands
- [x] Generic LAMBDAS `<T> [](x:T):T {...}`: closure type (C++ `auto`, not `std::function`), `T` deduced at a call, immediate invocation `( <T> lambda )(args)`
- [x] Generic function as a value/pointer: explicit instantiation `&:f<:T,...>` (including value arguments and type packs) and type-argument deduction from the target type (`:Function<...>` / the synonym `:Handler ::- :Function<...>`) — value `ptr<Function<...>>`, C++ `&name<args>`; the target type selects an overload, the argument target type is propagated in every call form, a static method is addressed as `&C::st`
- [x] Pseudo-variable `$^` (the result of the last statement/block, including the tail of
  `if`/`match`/`try`/loop branches; `try` without explicit `catch` and lambda bodies) — [Object naming](/en/docs/syntax/naming/)
- [x] System name `$0` (the current object inside a method body); implicit access to current object members without an explicit receiver (`field`, `method()`, `.field`, `.method`; C++ semantics, outside an instance method it is diagnosed)
- [ ] System name `$$` (the parent object) — reserved, not implemented
- [x] A second name of an existing type (`:A ::- T;`): a semantic synonym (one `type`), unlike `::=` (a new nominal type)
- [x] Static reflection (compiler builtins `_name_`): a type name, record fields/bases/methods, enum members,
  template parameters, static data members, declaration and field attributes, member kind/visibility, function
  signatures (`_return_type_of_`/`_parameters_of_`), navigation to the owning type (`_parent_of_`) — [Compiler builtins](/en/docs/syntax/reflection/)
- [x] Coroutines (`@[coroutine@]`, explicit frame type `AsyncTask<T>`/`AsyncGenerator<T>`/`SyncGenerator<T>`,
  `co_await` as an expression, `when_all`/`when_any`) and awaitable types (`@[awaitable@]`, the builtin
  `Awaitable`); task cancellation — `OperationCancelled` — [Multithreading and asynchrony](/en/docs/safety/concurrency/)

## Target C++

- [x] `--cpp-standard=<c++NN>` option (`c++11`…`c++26`, default `c++23`): the target C++ standard for
  the generated code. A construct/declaration not expressible under it is an **error** (fail-closed):
  the feature catalog (`target/cpp_features.hpp`) covers `if constexpr`/`consteval`/`constinit`/
  `requires`-clause/`co_await`/`if consteval`/`std::format`/`[[likely]]`/`[[no_unique_address]]`/
  `std::is_trivial_v` and standard attributes; the declarative requirement
  `@[cpp_std("<min>"[, "<removed>"])@]` (propagates over a namespace scope; a local attribute takes
  priority). Standard versions are hardcoded only for generated constructs; header/module requirements
  are declared in `.src` and checked dynamically.
- [x] Compile-time-context branch `if consteval` (`@[comptime@]` + "no condition" marker `_`; C++23) —
  [Conditions and loops](/en/docs/operators/flow/).
- [x] stdlib C++-interop modules (`\stdcpp\...`): containers (`string`, `string_view`, `vector`, `map`,
  `set`, `deque`, …), utilities (`cmath` + `lerp` C++20, `algorithm`, `utility` — `pair`/`make_pair`/`swap`,
  `tuple`, `chrono`, `format` C++20, `filesystem` — `std::filesystem::path` operations and free
  `<filesystem>` functions, `fstream`, `stdexcept`); the `string` module carries `std::string::npos`,
  `std::string::size_type` and all instance members of native classes in dot form (`.size`, `.data^`,
  `.first` — name protection from the keyword macro; called as `a.size()`; operator members `_eq_`/`_getitem_`
  have no dot); EVERY header module and builtin implementation declares a minimum `@[cpp_std@]` (on the `std::`
  scope / on the type declaration); variability by target OS/standard via
  `@_TARGET_OS_`/`@_OPTION_SWITCH_` and `@[cpp_std@]` (applies to a function/type/native import/native-class
  member; the check is performed on USE — for a function/method at the call site, for a type when its C++ name
  is materialized); built-in `@eprint` (stderr, symmetric to `@print`).

## References and memory management

- [x] Reference kinds: `shared`, `weak`, `unique` (including `@[deleter@]`); native
  `ptr`/`ref`/`rref`/`mptr` — only via an explicit `@[reftype(...)@]` (`@[dependent@]` is a view property;
  `T**` is the `ptr<ptr<T>>` composition).
- [x] Symbolic markers `&`/`&!`/`&*`/`&?` (and their `^` binding-constness variants), automatic kind
  inference when the type is omitted; the rule "the kind is given in exactly one position".
- [x] Operators `*`/`*^`/`&`/`&^`/`:=:`; access policies `AccessMutex`/`AccessRwMutex`/`AccessSingleThread`;
  `with(...)`; `@[pin@]`; the `@[lifetime@]` contract; `@[dependent@]` and `-Wdependent-*`; recursive
  reference diagnostics `-Wrecursive-*`.
- [x] C++ runtime (`trust::`): ownership uses standard types (`std::shared_ptr`/`std::weak_ptr`/
  `std::unique_ptr`); helpers `checked_deref`, `lock`/`lock_const`, `weak_upgrade`, `has_value`,
  `to_shared`/`to_unique`, unified owner-type factories `ref_from_value`/`ref_from_emplace`/`ref_from_emplace_as`
  (`OwnerFactory`), casts `shared_downcast`/`shared_upcast`/`weak_downcast`, `adopt`/`unique_adopt`;
  `Weak::lock()` is a std-like upgrade (exception at the capture
  site); `shared_from_this()`/`weak_from_this()` via `@[enable_shared_from_this@]`
  (`std::enable_shared_from_this`); in-place `shared` creation (`&* x := :T(args)`) without a temporary.
  Library modules: `atomic<T>` (`\atomic();` → `std::atomic<T>`, `atomic<shared<T>>` requires C++20),
  `IntrusivePtr<T>`/`IntrusiveBase` (`\intrusive();`, strong-only).
- [ ] Not implemented at the language level: containers of references, interprocedural borrows and
  returning a view from a function, `obj.*ref`, COW/clone syntax, the `not_null` wrapper, `try_lock` syntax.
  `@[lifetime@]` is validated as a contract; static region analysis and return escape rules are under
  development.

## Files, groups and packages

- [x] Files, groups and packages: file import (`\path(...)`) and group import (`\\group`, `\\group\dir`),
  first-level group import of a package (`\\\pkg`), import masks (glob visibility filter)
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
- [x] Module header (`.hppt`): the file's export set (without an automatic module namespace),
  a self-contained TU; also generated for declaration-only files (which have no `.cppt`); a rule in
  `--emit-module-deps`; the client TU includes the header (`#include "<enc>.hppt"`)
- [x] Bodies of exported **generic** functions and `@[comptime@]` free functions are published in
  the header: a client instantiates/uses them from another module; `.cppt` does not repeat them;
  a reference to `__::` from such a body is a Trust diagnostic
- [x] Standard C++ attributes and the GNU set: `@[nodiscard@]`/`@[deprecated@]`/`@[maybe_unused@]`/
  `@[no_unique_address@]`/`@[likely@]`/`@[unlikely@]` are generated as `[[...]]`; `@[always_inline@]`/`@[noinline@]`/
  `@[flatten@]`/`@[used@]`/`@[unused@]`/`@[visibility@]`/`@[aligned@]`/`@[packed@]`/`@[section@]`/`@[hot@]`/`@[cold@]` —
  as `[[gnu::...]]`; applicability and arguments are checked by semantics, see [Attributes](syntax/attributes/).
  `:Enum`/`:Variant` members accept `deprecated`/`maybe_unused`/`unused`/`visibility`/`aligned`; in an
  integer `:Enum` (C++ `enum` enumerators) attributes are generated after the name, while `used`/`section`
  apply only to a `:Variant`/Wrapped `:Enum` member (a static member; `used` on its out-of-class definition).

- [x] The export set determines the visible type: a forward in the interface → the client sees an
  incomplete type; a full definition in the interface → the client uses the type by value
- [x] A type definition in the body behind an interface forward is the owner's implementation: it is
  not published to the client and is generated in the owner's TU (the file gets its own `.cppt`)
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
  generated (calls/reads use the target's C++ name); the file header includes the owner's header
- [x] Type aliases (`:A ::- T;` / `:A ::- ns::T;`): a second name of the same `type`; the C++
  type name is the target's name
- [x] Namespace aliases by area (`a :- ns::;`): the target is a visible namespace area (module
  qualification is not required); the binding is expanded during name lookup, creates no C++ entity,
  and is not exported to importers (a warning is generated inside an interface block; re-export of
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
- [~] Full-fledged OOP: virtual methods `@[virtual@]`/`@[override@]`/`@[final@]`, user constructors/destructors and static members (methods and data, `Type::Name`) are implemented; basic `:Struct`/`:Class` are implemented, see [Classes](types/class/)

## Implementation boundaries (classes and functions)

- [ ] Classes: `member = value` (assignment to an existing member inside a class body) is not implemented and
  gives an explicit compile error; a nested record with its own type parameter list and addressing a nested
  type of a template owner from outside (`Box<Int32>::Kind`) are not supported.
- [ ] Lambdas: implicit capture `[=]`/`[&]`, init-capture `[name = expr]`, typed capture `[name:Type]`,
  reference capture of a smart handle (`[&*x]`/`[&?x]`/`[&!x]`) and of `unique`, capture of the receiver
  `$0`, of functions, type names, global/static variables are not supported; type packs and type sets in a
  lambda signature are an error; captures and default arguments of a generic lambda are not supported; a
  closure's purity is not expressed by a separate attribute. The direct immediate-call form `[](x){...}(5)`
  is not supported — the wrapped `( lambda )(args)` is required.
- [ ] Generic: a non-trailing pack, zip of several packs, fold/sizeof, pack values inside a function body and
  pack parameters in class templates are not supported; `Array<T...>` is invalid; a type parameter absent from
  the signature is diagnosed; a free generic operator does not support a type pack.
- [ ] Native targets: a name without `::` (`%name`, C linkage) cannot be overloaded (a C symbol has one C++ name).
- [ ] `@[willreturn@]` has no C++ emission (an analysis fact for diagnostics).
