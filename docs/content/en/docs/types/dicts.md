---
title: Dictionaries and sets (enumerations)
weight: 4
tags: [types, collections, oop]
---

## Dictionary (:Dict) {#dictionary}

A dictionary is a set of data of arbitrary type with element access by an integer index or by the
element name when it has one (this resembles both a tuple and a structure at once). A dictionary is always
one-dimensional, but each element may contain an arbitrary number of elements of any type, including
other dictionaries.

A dictionary literal is written in parentheses with a mandatory trailing comma:
`(,)` — an empty dictionary, `(1, two='2', name=3,)`. An element name can be written with the dot sigil
(`(.two='2',)`, for example to protect against the `@two` macro); the element type can be given explicitly: `.name:Int8=3`.

Dictionary elements can be accessed by name (`d.name`) or by an integer index (`d[0]`), which starts at 0 and may be
negative (counting from the end).

Adding a new element — `d []= value`, or an element with a name — `d []= ... (name=value,);`.

A positional literal without a type (`(1, 2, 3,)`) always creates a dictionary (`:Dict`; second name `:Dictionary`). A dictionary is
the only universal type: it can be converted to any other type by
passing it as an argument to the target type constructor.

Dictionary usage examples [in the playground](/en/playground/?file=dict).

## Enumeration (:Enum) {#enum}

*Enum* is a type with a limited list of members, each having a name and a value. All members have a
**single** value type, inferred by the common rules — from explicit member values or from an explicit
type annotation. The declaration literal is written as `(members,):Enum` or `:Enum(members)` (like a typed tuple).

```trust
Status ::= (OK=0, ERROR=1, BUSY=2,):Enum;   # members with explicit values; value type Int64
Color ::= (RED, GREEN, BLUE,):Enum;          # unnamed members — auto-increment from 0
Flag  ::= (LOW:Int8, HIGH,):Enum;            # an explicit member type sets the value type Int8
```

If element values are not given, the value type is the smallest signed integer that fits the number of members. An explicit type
of the form `name:Type` sets the value type forcibly (it must be the same for all members).

The C++ representation of an enumeration is determined by the value type: **integer** values (a machine integer with
or without sign) give an ordinary C++ `enum`. For C compatibility `@[export("TAG")@]` must be given.

For the remaining enumeration value types (`Bool`, strings, `Rational`, etc.) the wrapper structure `trust::Enum` is used.

## Variant (:Variant) and Tuple (:Tuple) {#variant}

*Variant* is a heterogeneous value type: each member has a name and **may carry a payload** (an analogue of
Rust/Swift enum with values). A value of a variant type holds EXACTLY one alternative (a wrapper over
`std::variant<...>`; trust identity — named alternatives and reflection). A member is given in the declaration literal:

- a member WITH a value (`name=value` or `name:Type=value`) — a **type-level constant**;
- a member WITHOUT a value (`name` / `name:Type`) — sets the value type.
- A language tuple with named fields is written as `:Tuple(...)` (trust identity, generated as
  `std::tuple<...>` in C++); the positional C++ template `std::tuple<T...>` (`<tuple>`, module
  `\\stdcpp\tuple()`) is a separate type with full C++ ABI; `:Tuple` is not its second name.

```trust
Data  ::= (i=42, s="text",):Variant;                 # type-level constants: Data.i, Data.s, count()
Shape ::= (Circle:Tuple(:Float64), Rect:Tuple(:Float64, :Float64), Empty,):Variant;
```

Usage examples [in the playground](/en/playground/?file=variant).
