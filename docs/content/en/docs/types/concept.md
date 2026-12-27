---
title: Type system
weight: 1
tags: [types, oop, collections, generics]
---

## Principles {#principles}

*TrustLang* has a **closed type system**: every new data type necessarily inherits from
(extends) one of the existing types. This resembles the `Object` model in Java, but without physical
inheritance (without boxing simple types into objects).
This approach is the basis for [generic programming](generics/), where a derived type inherits the set of operations of the "parent" type
and keeps working with all its descendants.

A type name starting with a colon (for example `:Int32`) is given after an identifier.
A type can be specified explicitly or inferred automatically.

Automatic type conversion is possible only between compatible types, otherwise an
explicit [type conversion](#conversion) is required.

## Type categories {#categories}

Data types are divided into **simple** (scalar, non-extensible) and **compound**
(container and user-defined) ones. A summary by category (details — on the corresponding
pages of the section):

| Category | Types | Page |
|---|---|---|
| Integers | `:Int8`…`:Int64`, unsigned synonyms (`:Byte`, `:Word`, `:DWord`), `:Bool` | [Numbers and tensors](numbers/) |
| Floating-point | `:Float16`, `:Float32`, `:Float64` | [Numbers and tensors](numbers/) |
| Arbitrary precision | rational `m\n` and `:BigInteger` (GMP) | [Numbers and tensors](numbers/) |
| Optional | declaration marker `x? : T`, explicit `:Optional<T>` (`std::optional<T>`) | [Optional values](optional/) |
| Strings | `:StrChar` (UTF-8), `:StrChar8/16/32`, `:StrWChar`, `:StrTChar` (chosen by the program) | [Character strings](strings/) |
| Ranges and arrays | `:Range`, `:Array` (one-dimensional, `std::vector`) | [Ranges, arrays and tensors](containers/) |
| Dictionaries | `:Dictionary` (positional and named elements) | [Dictionaries and sets](dicts/) |
| User-defined | enumerations `:Enum`, variants `:Variant`, tuples `:Tuple`, aliases `::=` (a new type) and `::-` (a second name of an existing one) | [Dictionaries and sets](dicts/) |
| Classes and records | `:Struct` (strictly POD), `:Class` (inheritance, visibility, nested types, virtual methods), class extension | [Classes](class/) |
| Functions | free functions and methods, named/optional parameters, purity attributes, type sets, lambdas, coroutines, overloading | [Functions](funcs/) |
| Native | import and forward declaration of C/C++ types and templates | [Native types](native/) |

Variables may store a value directly or be **reference** types — see [Memory management](../safety/memory/).

## Explicit type conversion {#conversion}

Explicit conversion is performed by calling a function with the target type name.

```trust
f := 3.14;          # Automatic type inference
b := 1:Bool;        # Explicit type annotation

# Explicit type conversion
n := :Int32(3.14);  # floating point → integer
b := :Bool(5);      # number → logical (0/1)
f := :Float64(n);   # integer → floating point
```

The conversion is performed **with range checking**: if the value does not fit the target type,
an error occurs — both at compile time for known values and at run time for
variables.

## Type operations {#operations}

The various operations on types and their use for type constraints are described in the section [type constraints](constraints/).
