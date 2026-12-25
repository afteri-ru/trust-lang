---
title: Compiler builtins (static reflection)
tags: [syntax, reflection, types]
description: Reserved names _name_(...) — compile-time static reflection of entities (type/declaration/member)
weight: 35
---

**Static reflection** in TrustLang is a set of **compiler** built-in functions that return information
about language entities (types, declarations, members) at compile time. Their names use the `_name_`
form (one underscore before and after the name), like Python "dunder" names; in capabilities they are
closer to C++ type traits and static reflection. The `_name_` spelling is a **family notation**: `name`
is a placeholder for a concrete reflector (`_name_of_`, `_data_members_of_`, …), not a reflector itself.

The model is an **entity handle** (an analogue of C++26 `std::meta::info`): reflection addresses an
ENTITY, not a string. An entity is given by a **handle expression** — `_type_of_(x | :T)`,
`_decl_of_(name)`, `_member_of_(:T, "name")` — and the reflector **queries** (`_name_of_`,
`_annotations_of_`, `_access_of_`, …) apply uniformly to an entity. A handle exists only at compile
time: it **must** be an argument to a query.

They are **not** program identifiers: `_name_` cannot be declared, used as a value, or overridden.
The compiler recognises them by a closed registry: an unknown `_name_` in call position is an error
(`-Wreflect-unknown`) with a hint for the closest name. System operator dunder names (`_eq_`,
`_getitem_`, `_call_`, …) are a separate, also closed namespace: they may be **declared** as operator
functions, but cannot be called as reflectors; an equivalent spelling is the symbol (`==`, `` `[]` ``,
`` `` ``) or a system-name literal.

## Rules

- Both name forms — the surface `` `name_of` `` and the reserved `_name_of_` — are **full equivalents**;
  the tables below use the reserved form for brevity, while new code should prefer the surface form.
- A **type argument** is written **only** with the `:` sigil — `:T` (in `_member_of_(:T, "field")` and
  type reflectors). A bare name in value position is a value (its type).
- Handle expressions (`_decl_of_`/`_member_of_`) are valid **only** as a query argument.
- The result is an ordinary language value (`:StrChar`, `:Bool`, `:Int64`, `:Array<StrChar>`,
  `:MetaInfo`, `:Dict<StrChar, MetaInfo>`) fully computed at compile time.
- A wrong entity kind, unknown name or wrong arity is **always an error**; no "empty default" is
  substituted (`-Wreflect-*`).
- There is no dynamic reflection: all queries fold at compile time. The opt-in `-freflection` enables
  **only** a type name from a string variable for the check operators (`~`/`<~`/`<~~`); identity remains
  `type`, the name is only a lookup key. See [Operators](../operators/operators/).

> Reflectors returning `:Array`/`:Dict` require those types to be available: import `\std();`
> (the language does not auto-load the standard library).

## Entity handles

| Handle | Meaning |
|---|---|
| `_type_of_(x \| :T)` | a TYPE entity: the type of value `x` or of type `T` |
| `_decl_of_(name)` | a DECLARATION entity by a variable/function/type name |
| `_member_of_(:T, "name")` | a MEMBER entity of type `T` by name (field/method/enumerator/alternative) |

## Entity queries

| Call | Result | Meaning |
|---|---|---|
| `_name_of_(entity)` | `:StrChar` | name of the entity (type/declaration/member name) |
| `_type_of_(entity)` | `:MetaInfo` | type of the entity as a value (for an alternative — the payload type) |
| `_structure_(entity)` | `:StrChar` | static structure of the type (see below) |
| `_annotations_of_(entity)` | `:Array<StrChar>` | attribute names (declaration or record field; attachment order) |
| `_has_annotation_(entity, "n")` | `:Bool` | whether the entity has attribute `n` |
| `_annotation_of_(entity, "n")` | `:Array<StrChar>` | attribute arguments; an absent attribute is an error |
| `_access_of_(entity)` | `:StrChar` | record field visibility: `"public"`/`"protected"`/`"private"` |
| `_is_alternative_(entity)` | `:Bool` | whether a member is a variant value alternative, not a constant member |
| `_value_of_(entity)` | `:Int64` | enumerator value of an enum or of a variant constant member |
| `_parent_of_(entity)` | `:MetaInfo` | owning type of a member (a type/declaration entity is an error) |

`_annotations_of_`/`_has_annotation_`/`_annotation_of_` work for a **declaration** (`_decl_of_`) and a
**record field** (`_member_of_`); other members do not reflect attributes.

**Function signature** (the entity is a function declaration via `_decl_of_`):

| Call | Result | Meaning |
|---|---|---|
| `_return_type_of_(entity)` | `:MetaInfo` | declared return type of a function (a non-function is an error) |
| `_parameters_of_(entity)` | `:Array<MetaInfo>` | declared **types** of the function parameters (names are not reflected) |


An `x:MetaInfo` value is the single value of static reflection (an analogue of C++26 `std::meta::info`):
it compares by type **identity** (`==`/`!=`) and prints its canonical name (`@print("{}\n", t)`).



## Structure of a type

`_structure_(entity)` — a static description of the type's shape (a compile-time string literal):

- record — `Name{field: Type, …}` in declaration order (including **private** fields);
- variant — `Name{member[: Type], …}` (an alternative with payload shows its type; a bare alternative and
  a constant member show the name only);
- enum — `Name{member, …}`;
- any other type — just the type name.

This is the "STRUCTURE" axis of printing (the type's shape), the counterpart of the "DATA" axis (values
in `@print`).

## Type kind and composition

| Call | Result | Meaning |
|---|---|---|
| `_is_record_(entity)` | `:Bool` | the entity's type is a record (struct/class) |
| `_is_enum_(entity)` | `:Bool` | the type is an enumeration |
| `_is_variant_(entity)` | `:Bool` | the type is a variant |
| `_is_template_(entity)` | `:Bool` | the type is a template (has template parameters) |
| `_is_scoped_enum_(entity)` | `:Bool` | the type is a scoped/wrapped enum (`:Enum` with a non-integer value type, the `trust::Enum` wrapper; `false` for the integer C representation) |
| `_is_complete_type_(entity)` | `:Bool` | the entity's type is complete (record shape materialized, not a forward declaration) |
| `_is_field_(entity)` | `:Bool` | the member is a record data field |
| `_is_method_(entity)` | `:Bool` | the member is a record method |
| `_is_enumerator_(entity)` | `:Bool` | the member is an enum enumerator |
| `_is_constant_member_(entity)` | `:Bool` | the variant member is a constant (has a value), not an alternative |
| `_data_members_of_(entity)` | `:Dict<StrChar, MetaInfo>` | own fields: name → type identity (declaration order) |
| `_data_member_names_of_(entity)` | `:Array<StrChar>` | own field names (declaration order) |
| `_all_data_members_of_(entity)` | `:Dict<StrChar, MetaInfo>` | fields including bases: own, then direct bases, then their bases |
| `_bases_of_(entity)` | `:Array<MetaInfo>` | direct base types (declaration order) |
| `_methods_of_(entity)` | `:Array<StrChar>` | names of type members, lexicographically (overloads collapse into one key) |
| `_enumerators_of_(entity)` | `:Array<StrChar>` | enumerator names (declaration order) |
| `_alternatives_of_(entity)` | `:Array<StrChar>` | alternative (payload/bare) member names of a variant (declaration order) |
| `_template_parameters_of_(entity)` | `:Array<StrChar>` | template parameter names; empty for a non-template |
| `_static_data_members_of_(entity)` | `:Dict<StrChar, MetaInfo>` | STATIC data members of a record declaration: member name → type identity (declaration order) |

A wrong entity kind (e.g. fields of a non-record type, enumerators of a non-enum, a forward declaration)
is an **explicit error**.

## Operators

| Call | Result | Meaning |
|---|---|---|
| `operator_name_of(`operator`)` | `:StrChar` | system (dunder) name of an operator by its literal: `operator_name_of(`==`)` → `"_eq_"`; an unknown operator is an error |

The argument is an operator system-name literal (a symbol), not a type or a value.

## Example

```python
\std();
:Animal ::= :Class{ age:Int32 := 0; };
:Dog ::= :Animal{ @[maybe_unused@] breed:StrChar := ""; };

@main():Int32 := {
    tn  := _name_of_(:Dog);                              # "Dog"
    ti  := _type_of_(:Dog);                              # :MetaInfo — type identity
    names := _data_member_names_of_(:Dog);               # ["breed"]
    acc := _access_of_(_member_of_(:Dog, "breed"));      # "public"
    ann := _annotations_of_(_member_of_(:Dog, "breed")); # ["maybe_unused"]
    @print("{} {} {} {}\n", tn, names[0], acc, ann[0]);
    return 0;
}
```

## Help and tooling

- `-Whelp-reflect` — list of all compiler builtins with descriptions (a projection of the compiler
  registry).
- LSP completion includes reflector names.
