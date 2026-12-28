---
title: Compiler builtins and reflection
tags: [syntax, reflection, types]
description: Reserved names _name_(...) — compile-time static reflection of entities (type/declaration/member)
weight: 35
---

**Compiler** built-in functions have the form `_name_` (one underscore before and after the name)
and resemble Python "dunder" names, but only one underscore is used.

Static reflection is information about code, implemented similarly to C++ static reflection.
In general it returns an **entity handle** (an analogue of C++26 `std::meta::info`), which contains
all information about the object. With built-in query functions (`_name_of_`, `_annotations_of_`, `_access_of_`, …)
you can obtain information about any entity in a uniform way. A handle exists only at compile time.

The compiler recognises built-in functions by a closed registry: an unknown `_name_` in a call
position is an error `-Wreflect-unknown` with a hint of the closest name. System operator names
(`_eq_`, `_getitem_`, `_call_`, …) form a separate, likewise closed space: they can be **declared**
as operator functions, but cannot be called as reflectors; the equivalent notation of operators is a symbol (`==`, `` `[]` ``,
`` `` ``) or a system-name literal.

## Rules {#rules}

- Both name forms — the surface `` `name_of` `` and the reserved `_name_of_` — are **complete equivalents**; below,
  for brevity, the reserved form is used, while new code should prefer the surface form.
- A **type argument** is written **only** with the `:` sigil — `:T` (in `_member_of_(:T, "field")` and
  type reflectors). A bare name in a value position is a value (its type).
- Handle expressions (`_decl_of_`/`_member_of_`) are valid **only** as a query argument.
- The result is an ordinary language value (`:std::string`, `:Bool`, `:Int64`, `:std::vector<std::string>`, `:MetaInfo`,
  `:Dict` — heterogeneous, values `:MetaInfo`), fully computed at compile time.
- An error situation (wrong kind of entity, unknown name, wrong arity) is **always an error**;
- There is no dynamic reflection: all queries are folded at compile time. `-freflection` allows
  **only** a type name from a string variable for the check operators (`~`/`<~`/`<~~`). See [Operators](../operators/operators/).

## Example {#example}

```trust

\\std();
:Animal ::= :Class{ age:Int32 := 0; };
:Dog ::= :Animal{ @[maybe_unused@] breed:std::string := ""; };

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

## Help and tools {#help}

- `-Whelp-reflect` — the list of all built-in reflectors with descriptions (a projection of the compiler registry).
- LSP completion includes the names of built-in functions.
