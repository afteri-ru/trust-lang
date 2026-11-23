---
title: Compiler builtins (static reflection)
tags: [syntax, reflection, types]
description: Reserved names _name_(...) — compile-time static reflection of types and declarations
weight: 35
---

**Static reflection** in TrustLang is a set of **compiler** built-in functions that return information
about types and declarations at compile time. Their names use the `_name_` form (one underscore
before and after the name), like Python "dunder" names; in capabilities they are closer to C++ type
traits and static reflection. The `_name_` spelling is a **family notation**: `name`
is a placeholder for a concrete reflector (`_typename_`, `_fields_`, …), not a reflector itself.

They are **not** program identifiers: `_name_` cannot be declared, used as a value, or overridden.
The compiler recognises them by a closed registry: an unknown `_name_` in call position is an
error (`-Wreflect-unknown`) with a hint for the closest name. System operator dunder names (`_eq_`,
`_getitem_`, `_call_`, …) are a separate, also closed namespace: they may be **declared** as
operator functions, but cannot be called as reflectors; an equivalent spelling is the symbol (`==`,
`` `[]` ``, `` `()` ``) or a system-name literal.

## Rules

- A reflector is called like a function: `_typename_(:Point)`, `_fields_(x)`. Both name forms —
  the surface `` `typename` `` and the reserved `_typename_` — are **full equivalents**; the tables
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
| `_typename_(x)` | `:StrChar` | name of the static type of `x` |
| `_typename_(:T)` | `:StrChar` | name of type `T` |

```python
\std();
:Point ::= :Struct{ x:Int32 := _; y:Int32 := _; };
p:Point := _;
tn := _typename_(p);        # "Point"
tt := _typename_(:Point);   # "Point"
```

A type alias (`:A ::- T`) binds a **name**, not a new type (the same `TypeId`); reflection returns
the canonical name of the target.

## Record fields

| Call | Result | Meaning |
|---|---|---|
| `_fields_(T \| x)` | `:Dict<StrChar, StrChar>` | own fields: name → type name (declaration order) |
| `_fieldnames_(T \| x)` | `:Array<StrChar>` | own field names (declaration order) |
| `_allfields_(T \| x)` | `:Dict<StrChar, StrChar>` | fields including bases: own, then direct bases, then their bases |

`:Dict` keys cannot be enumerated by language means, so field names are obtained through
`_fieldnames_` (or `_allfields_` with inheritance). A non-record type, or a forward declaration
(shape not materialized), is an error.

```python
\std();
:Animal ::= :Class{ age:Int32 := _; };
:Dog ::= :Animal{ breed:Int32 := _; };
d:Dog := _;
names := _fieldnames_(d);   # ["breed"]
all   := _allfields_(:Dog); # breed -> "Int32", age -> "Int32"
```

## Bases and methods

| Call | Result | Meaning |
|---|---|---|
| `_bases_(:T)` | `:Array<StrChar>` | direct base types (declaration order) |
| `_methods_(:T)` | `:Array<StrChar>` | names of type members, lexicographically |

`_methods_` reflects member **keys**: overloads of one name collapse into a single entry. The order
is lexicographic (not declaration order).

## Enumerations and templates

| Call | Result | Meaning |
|---|---|---|
| `_enumeratornames_(:E)` | `:Array<StrChar>` | enumerator names (declaration order) |
| `_templateparams_(:T)` | `:Array<StrChar>` | template parameter names; empty for a non-template |

An abstract template type cannot be spelled as a regular type (instantiation is required), so
`_templateparams_(:Box)` resolves the template name through its declaration without instantiating it.

## Declaration attributes

| Call | Result | Meaning |
|---|---|---|
| `_attributes_(decl)` | `:Array<StrChar>` | attribute names of the declaration (attachment order) |
| `_hasattribute_(decl, "name")` | `:Bool` | whether the declaration has attribute `name` |
| `_attribute_(decl, "name")` | `:Array<StrChar>` | attribute arguments; an absent attribute is an error |
| `funcname(`operator`)` | `:StrChar` | system (dunder) name of an operator by its literal: `funcname(`==`)` → `"_eq_"`; an unknown operator is an error |

`decl` is a variable, function or type name resolvable to a declaration. `:T` denotes the type
declaration as spelled. If the name is an overload set, attributes are reflected only when all
overloads carry the same attribute set (otherwise an ambiguity error).

**Attributes of record fields** are addressed by the pair "type declaration + field name" (the owner
of a field's attributes is the member declaration):

| Call | Result | Meaning |
|---|---|---|
| `_fieldattributes_(:T, "field")` | `:Array<StrChar>` | field attribute names (attachment order); an unknown field is an error |
| `_hasfieldattribute_(:T, "field", "name")` | `:Bool` | whether the field has attribute `name` |
| `_fieldattribute_(:T, "field", "name")` | `:Array<StrChar>` | attribute arguments; an absent attribute is an error |

```python
\std();
@[dependent@]
Widget ::= :Class{ id:Int32 := _; };
names := _attributes_(:Widget);              # ["dependent"]
has   := _hasattribute_(:Widget, "dependent"); # true
args  := _attribute_(:Widget, "dependent");    # [] (attribute without arguments)

:Point ::= :Struct{ x:Int32 := _; @[maybe_unused@] y:Int32 := _; };
fnames := _fieldattributes_(:Point, "y");              # ["maybe_unused"]
fhas   := _hasfieldattribute_(:Point, "y", "maybe_unused"); # true
```

## Help and tooling

- `-Whelp-reflect` — list of all compiler builtins with descriptions (a projection of the compiler
  registry).
- LSP completion includes reflector names.