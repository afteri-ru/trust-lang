---
title: Call model, extensions and dispatcher
weight: 7
tags: [types, functions, dispatch]
---

The call model defines unified rules for `x.f(y)`, `f(x, y)` and `X::f(x, y)`, and a
single mechanism for extending type behaviour without modifying the type definition.
The goal is code clarity and protection against silent substitution: a call has a
canonical spelling, and a conflict between call variants is diagnosed explicitly.

> **Status:** implemented: `x.f(y)` — only type members and extensions in the type's namespace area
> (`Class:: { ... }`), explicit member replacement `@[supersede@]`, a single "type member" entity
> (class body, native import, builtin `=`-definition, type-scope extension), restricted receiver
> conversions, explicit `X::m(x, y)` form, scope-aware generic bounds (definition-site), runtime
> selection for `:Variant` and type-set values. The current state is reflected in
> [Implementation status](../status/).

## One entity — a type member {#one-entity}

A method and an extension are one entity: a **type member**. A member is one record (signature +
optional definition) with the receiver in the first slot; `x.f(y)` calls a member of the type surface.

- **Method** — a member declared in the type body (`:Class`/`:Struct` or a native import); its body has
  access to the current object `$0` and the class member visibility.
- **Type-scope extension** — a free function in the type's namespace area (`Class:: { f(x: Class, ...) }`,
  the class declared earlier): a first-class extension of the class surface — it adds a new method or
  (with `@[supersede@]`) replaces an existing member definition. It is a free function: it has no access
  to private type members.
- **One registration path:** class body, native import (`::-`/`:=`/`::=`), builtin `=`-definition and
  type-scope extension are syntaxes of the same type-member model; nativeness is a target projection
  detail, not a separate member kind (vtable/C++ class remain unchanged).

## One-way translation {#direction}

`x.f(y)` calls a type member with the receiver as argument 0. There is no reverse translation:

- `x.f(y)` — a member call (method or type-scope extension); an ordinary free function is not
  dot-callable;
- `f(x, y)` outside a type body — **always** a free function (lexical lookup; never a method); inside
  a type body, unqualified `f(args)` looks the name up in the type's member surface first (a member
  hides an outer name, C++ model): an instance method `f` makes it a member call with an implicit
  `this` (the common method path), otherwise it is a free function;
- `X::m(x, y)` — a method in functional form, only through explicit qualification;
- `Class::f(x, y)` — an explicit call of a type-scope extension from the `Class` namespace area;
- `x.f` without a call — only a field/member; no bound "method value" is created from an extension;
- **named arguments** (`.name = value`) are supported in ordinary calls of functions, methods and
  constructors (record/native), but not in the explicit-template-argument form `:f<:T>(...)` or in the
  `:Variant` alternative constructor — these forms require positional arguments (explicit diagnostic);
- **template constructor:** class-template arguments are fixed by the target type (without a concrete
  target, named constructor arguments produce an explicit fail-closed diagnostic), while the constructor's
  own type parameters (`<U> C(...)`) are deduced from the call arguments.

## Type namespace area {#lookup}

Type-scope extensions are declared **only in the receiver type's namespace area** (`Type:: { ... }`),
including the namespace areas of the receiver's base types; template instances use the owner's name.
Lookup is lexical, in the declaration scope of the owner type (not in an arbitrary scope of the call site),
with no ADL: importing the type alone does not bring an extension; the extension
declaration must be visible.

- `A::f` and `B::f` for different types do not conflict; the extension surface is limited to the type;
- a type-scope extension is visible and applicable to a derived type (base type namespace area);
- an extension has no access to private members (it is a free function);
- the explicit functional form is `Class::f(x, y)`.

## Resolution of `x.f(y)` {#resolution}

A dot call builds **one candidate set** — the receiver type's member surface: member overloads and
visible type-scope extensions (`Class::f`).

1. Candidates (members and type-scope extensions) are ranked by ordinary overload resolution.
2. **Explicit member replacement:** a type-scope extension with `@[supersede@]` that matches a member
   signature wins over the replaced member (`OverloadPreference::kSupersede`).
3. **overloadable `.`** (`_dot_(name: StrChar): T`) — fallback when neither a member nor a type-scope
   extension is found.
4. Receiver conversions for a type-scope extension in dot form are restricted (see below).

## Member replacement: `@[supersede@]` {#conflict}

Silent substitution of the base implementation is forbidden. A type-scope extension matching a member
signature must be marked `@[supersede@]`:

- `@[supersede@]` + matching member → the extension replaces the member, with the declaration-time
  warning `member-superseded` (Warning by default; raise with `-Wmember-superseded=error`);
- a collision without the attribute → error (add `@[supersede@]` or rename);
- `@[supersede@]` without a matching member → error;
- `@[supersede@]` on a non-type-scope extension → error.

An extension with a different name/signature is a new member or an ordinary overload and needs no
attribute. The rule applies to built-in/predeclared types as well (`Str:: { ... }`).

## Receiver conversion restrictions {#receiver}

To match a receiver against the first parameter of a **type-scope extension** in dot form,
only the following are allowed:

- exact type match (alias — the same type);
- reference binding (per reference-kind binding rules, without implicit value→smart-ref
  wrapping and without dereference);
- conversion to a base class (upcast).

Other implicit receiver conversions (numeric promotions, string-family conversions,
user-defined conversions, `Optional`, implicit dereference) are forbidden; if a type-scope
candidate is rejected only by this rule, a diagnostic with the reason is issued.
Method ranking keeps the existing rules for C++ compatibility.

## Generic code in one form {#generics}

Type-parameter constraints and generic function bodies are written via `x.f(y)` and
use the same single resolution, so they cover:

- type methods;
- type-scope extensions (including generic extensions with a type-parameter receiver).

Constraint satisfaction is checked in the **lexical scope of the constrained entity's
declaration** (definition-site), not at the instantiation site: otherwise satisfaction
would depend on imports of the particular caller module (silent substitution and
instantiation divergence). Methods remain a type-keyed fact; scope dependence applies
only to type-scope extensions. A structural bound's method requirement that can be satisfied
by a type-scope extension is not projected into the C++ constraint — the trust semantics check
is the source of truth (field requirements remain in `requires`).

## Runtime dispatcher {#dispatcher}

A dispatcher is not a separate language entity or a stored fact. When static types
determine a single implementation, codegen emits a direct call — no table/dispatcher is
created at all. Runtime selection is generated branching at the call site; `semantic`
builds the selection plan (a single fact), and `transpiler` emits it.

Runtime selection appears **only** when the receiver's static type is statically
undetermined and only for closed sets enumerable from the carrier type:

- **`:Variant`** — selection by alternative index (`std::get<I>` over all alternatives);
- **type-set value** (`:A + :B`) — selection by `std::variant` branch index.

Completeness (every alternative has an applicable implementation — a method or a
type-scope extension) is checked at compile time; otherwise an explicit
diagnostic. There is no implicit `default`/fallback: use `match` for other behaviour.

- **open set** (`:Any`, unconstrained/erased type parameter, open native class base): no
  implicit runtime dispatcher is generated — an explicit diagnostic refers to
  `match`/an explicit cast;
- **closed class hierarchy**: the call is determined by static resolution (a method or
  extension on the base) or the C++ vtable (`@[virtual]`/`@[override]`); for dispatch by
  dynamic type use `match`, an explicit cast, or a virtual method;
- `@[virtual]`/`@[override]` and C++ virtual methods remain on the C++ vtable path and
  are not replaced;
- runtime type checks that require dynamic identity are fail-closed when
  `-fno-method-tables` or `-fno-runtime-type-info` is set (single check planner).

The implementation set is lexically closed at the call site (no ADL, no runtime
registration); branching order is deterministic. The dispatch key is the receiver
(argument 0); multimethods are outside the current model.

## C++ compatibility and projection {#cpp}

- Type members (including native imports and builtin `=`-definitions) and type-scope extensions
  form one surface; a method call compiles to an ordinary C++ call `(x).f(y)` (vtable/static,
  no wrappers), and the semantics of existing C++ code do not change.
- A type-scope extension is emitted as an ordinary free function; a dot call compiles to its
  call (`ns::f(x, y)` / `Class::f(x, y)`). The class is not modified.
- An extension namespace associated with a type is mapped to a C++ name through the target
  contract (`target`): in C++ a class and a same-named namespace are incompatible, so an
  extension-namespace segment is encoded by the single scope-aware codec (`Class::` → `Class$::`);
  a type whose name repeats a declared namespace in the same scope is a semantic error. Ordinary
  namespaces and type names keep their standard C++ names; the codec is injective (`I$` does not
  collide with `I_ns` or internal `$<enc>`/`$$<enc>` suffixes).

## Rejected alternatives {#rejected}

- **Full symmetry** (methods as free names, automatic `f(x,y) → x.f(y)` translation):
  every call would have two equivalent spellings with no canonical form, method names
  would enter the free namespace, and the substitution surface would grow.
- **A free function via dot and "virtualization" of arbitrary arguments**: the academic
  `x.f(y) → f(x,y)` model ignores namespace areas and lets unrelated functions substitute
  operations; here `x.f(y)` is only a type member (method or type-scope extension).
- **ADL lookup**: implicit dependence on argument types and their namespaces makes
  implementation selection unpredictable and violates lexical lookup.
- **Silent member replacement by an extension**: contradicts protection against silent
  substitution — replacement requires explicit `@[supersede@]` and is warned about.
- **Instantiation-site bound checking**: constraint satisfaction would depend on the
  caller module's imports.
- **Explicit dispatcher declaration**: not required while a statically unambiguous
  call needs no dispatcher; multimethods are outside this scope.

