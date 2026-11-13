---
title: Compiler builtins (static reflection)
tags: [syntax, reflection, types]
description: Reserved names __name__(...) — compile-time static reflection of types and declarations
weight: 35
---

**Static reflection** in TrustLang is a set of **compiler** built-in functions that return information
about types and declarations at compile time. Their names use the `__name__` form (two underscores
before and after the name), like Python "dunder" names; in capabilities they are closer to C++ type
traits and static reflection. The `__name__` (or `__<name>__`) spelling is a **family notation**: `name`
is a placeholder for a concrete reflector (`__typename__`, `__fields__`, …), not a reflector itself.

They are **not** program identifiers: `__name__` cannot be declared, used as a value, or overridden.
The compiler recognises them by a closed registry: an unknown `__name__` in call position is an
error (`-Wreflect-unknown`) with a hint for the closest name. System operator dunder names (`__eq__`,
`__getitem__`, `__call__`, …) are a separate, also closed namespace: they may be **declared** as
operator functions, but cannot be called as reflectors; an equivalent spelling is the symbol (`==`,
`` `[]` ``, `` `()` ``) or a system-name literal.

## Rules

- A reflector is called like a function: `__typename__(:Point)`, `__fields__(x)`. Both name forms —
  the surface `` `typename` `` and the reserved `__typename__` — are **full equivalents**; the tables
  below use the reserved form for brevity, while new code should prefer the surface form.
- A **type argument** is written **only** with the `:` sigil — `:Point`. A bare name is a value; if a
  reflector needs a type, the compiler reports `-Wreflect-arg`.
- The result is an ordinary language value (`:StrChar`, `:Bool`, `:Array<StrChar>`,
  `:Dict<StrChar,StrChar>`) fully computed at compile time; the generated C++ already contains the
  computed values.
- A wrong entity kind, unknown name or wrong arity is **always an error**; no "empty default" is
  substituted (`-Wreflect-*`).
- There is no dynamic field/method reflection: structural checks `~~`/`~~~` are compile-time only.
  The opt-in `-freflection` enables **only** a type name from a string variable for the check operators
  (`~`/`<~`/`<~~`); identity remains `TypeId`, the name is only a lookup key (canonical
  namespace-qualified; a duplicate name is an explicit error). See [Operators](../operators/operators/).

> Reflectors returning `:Array`/`:Dict` require those types to be available: import `\std();`
> (the language does not auto-load the standard library).

## Type name

| Call | Result | Meaning |
|---|---|---|
| `__typename__(x)` | `:StrChar` | name of the static type of `x` |
| `__typename__(:T)` | `:StrChar` | name of type `T` |

```python
\std();
:Point ::= :Struct{ x:Int32 := _; y:Int32 := _; };
p:Point := _;
tn := __typename__(p);        # "Point"
tt := __typename__(:Point);   # "Point"
```

A type alias (`:A ::- T`) binds a **name**, not a new type (the same `TypeId`); reflection returns
the canonical name of the target.

## Record fields

| Call | Result | Meaning |
|---|---|---|
| `__fields__(T \| x)` | `:Dict<StrChar, StrChar>` | own fields: name → type name (declaration order) |
| `__fieldnames__(T \| x)` | `:Array<StrChar>` | own field names (declaration order) |
| `__allfields__(T \| x)` | `:Dict<StrChar, StrChar>` | fields including bases: own, then direct bases, then their bases |

`:Dict` keys cannot be enumerated by language means, so field names are obtained through
`__fieldnames__` (or `__allfields__` with inheritance). A non-record type, or a forward declaration
(shape not materialized), is an error.

```python
\std();
:Animal ::= :Class{ age:Int32 := _; };
:Dog ::= :Animal{ breed:Int32 := _; };
d:Dog := _;
names := __fieldnames__(d);   # ["breed"]
all   := __allfields__(:Dog); # breed -> "Int32", age -> "Int32"
```

## Bases and methods

| Call | Result | Meaning |
|---|---|---|
| `__bases__(:T)` | `:Array<StrChar>` | direct base types (declaration order) |
| `__methods__(:T)` | `:Array<StrChar>` | names of type members, lexicographically |

`__methods__` reflects member **keys**: overloads of one name collapse into a single entry. The order
is lexicographic (not declaration order).

## Enumerations and templates

| Call | Result | Meaning |
|---|---|---|
| `__enumeratornames__(:E)` | `:Array<StrChar>` | enumerator names (declaration order) |
| `__templateparams__(:T)` | `:Array<StrChar>` | template parameter names; empty for a non-template |

An abstract template type cannot be spelled as a regular type (instantiation is required), so
`__templateparams__(:Box)` resolves the template name through its declaration without instantiating it.

## Declaration attributes

| Call | Result | Meaning |
|---|---|---|
| `__attributes__(decl)` | `:Array<StrChar>` | attribute names of the declaration (attachment order) |
| `__hasattribute__(decl, "name")` | `:Bool` | whether the declaration has attribute `name` |
| `__attribute__(decl, "name")` | `:Array<StrChar>` | attribute arguments; an absent attribute is an error |
| `funcname(`operator`)` | `:StrChar` | system (dunder) name of an operator by its literal: `funcname(`==`)` → `"__eq__"`; an unknown operator is an error |

`decl` is a variable, function or type name resolvable to a declaration. `:T` denotes the type
declaration as spelled. If the name is an overload set, attributes are reflected only when all
overloads carry the same attribute set (otherwise an ambiguity error). Attributes of **fields** are
not reflected yet (a field has no addressable name outside an object).

```python
\std();
@[borrowed@]
Widget ::= :Class{ id:Int32 := _; };
names := __attributes__(:Widget);              # ["borrowed"]
has   := __hasattribute__(:Widget, "borrowed"); # true
args  := __attribute__(:Widget, "borrowed");    # [] (attribute without arguments)
```

## Help and tooling

- `-Whelp-reflect` — list of all compiler builtins with descriptions (a projection of the compiler
  registry).
- LSP completion includes reflector names.