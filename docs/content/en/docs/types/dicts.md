---
title: Dictionaries and sets (enumerations)
weight: 4
tags: [types, collections, oop]
---

Working examples with the actual behavior of the current version can be run in the playground:
[dictionary](/en/playground/?file=dict), [dictionary with mixed types](/en/playground/?file=dict_mixed),
[enumeration and variant](/en/playground/?file=enum_variant).

## Dictionary (:Dictionary)

A dictionary is a set of data of an arbitrary type with access to elements by an integer index or by the
name of the element (if present) (it resembles both a tuple and a structure). A dictionary is always
one-dimensional, but each element can contain an arbitrary number of elements of any type, including
other dictionaries.

A dictionary literal is written in parentheses with a mandatory trailing comma:
`(,)` — an empty dictionary, `(1, two='2', name=3,)`. An element name can be written with the dot sigil
(`(.two='2',)` — the same, but the name is protected from macro substitution); a typed element is
`.name:Int8=3`. Access to an element — by name through a dot after the name of
the variable (`d.name`) or by an integer index (`d[0]`), which starts at 0 and can be
negative (counting from the end). A dictionary is **read-only**: assignment `d[name] = value` and
`d.name = value` is a compilation error. Adding elements: positional — `d []= value`; named —
`d []= ... (name=value,);` (spread merge) or `d.extend((name=value,));` (`d []= (name=value,)` without `...`
appends a positional element whose value is a nested dictionary). For a mutable map use
`std::unordered_map`/`std::map`. The number of elements — the method `size()`.

A positional literal without specifying a type (`(1, 2, 3,)`) always creates a dictionary (`:Dictionary`). A dictionary is
the only universal type: it can be cast to any other type, for which it is enough
to pass it as an argument to the cast/constructor of the target type (see
[Type conversion](concept/)).

## Enumeration (:Enum) {#enum}

*Enum* is a type with a limited list of members, each of which has a name and a value. All members have a
**single** value type, which is inferred by the general rules — from the explicit values of the members or from an explicit
type annotation. The declaration literal is written in the postfix form `(members,):Enum` or the prefix
`:Enum(members)` (as for a typed tuple); the trailing comma is mandatory.

```python
Status ::= (OK=0, ERROR=1, BUSY=2,):Enum;   # members with explicit values; the value type is Int64
Color ::= (RED, GREEN, BLUE,):Enum;          # bare members — autoincrement from 0
Flag  ::= (LOW:Int8, HIGH,):Enum;            # the explicit type of a member sets the value type Int8
```

If there are no explicit values, the value type is the minimal signed integer by the number of members; the explicit annotation
`name:Type` forces the value type (it must be the same for all members). Comparison of
members is performed **by value**, not by position.

The C++ representation of an enumeration is determined by its value type: an **integer** value type
(a signed/unsigned machine integer) → a plain C++ `enum TAG : underlying` (C-compatible; the tag is the
Trust name or `@[export("TAG")@]`); a **non-integer** one (`Bool`, strings, `Rational`, …) → the
`trust::Enum` wrapper struct. The `count()`/`fromName()`/`fromValue()` helpers and printing exist for
both representations.

Access to a member — through the type name: `Status.OK`. Classic methods (through the type name):
`count()` (the number of members), `fromName(name)` (a member by name), `fromValue(value)` (a member by value).
`fromName()`/`fromValue()` raise an **exception** (`trust::Error`) when no member matches — catchable
by a `{| ... |}` block; there is no default value on a miss (the value set of an enumeration is closed over
its members).

Access to a member (`Status.OK`, `Data.i`) and the methods `count()`/`fromName()`/`fromValue()` are **implemented**
(example — [enumeration and variant](/en/playground/?file=enum_variant)).

> An enumeration value can be **printed** with a format string (`@print("{}", c)`) — the **name of the
> active member** is generated (from the member table); a value with no matching member is printed as `<Type>`.
> Comparison of members (`==`, `!=`, `<`, `>`, `<=`, `>=` — always **by value**), `count()`,
> `fromName()`, `fromValue()` and format-string printing are available.

## Variant (:Variant) {#variant}

*Variant* is a heterogeneous value type: each member has a name and **may carry a payload** (an analog of
a Rust/Swift enum with values). A value of a variant type holds EXACTLY one alternative (a wrapper over
`std::variant<...>`). A member is given in the declaration literal:

- a member WITH a value (`name=value` or `name:Type=value`) — a **type-level constant**;
- a member WITHOUT a value (`name` / `name:Type`) — a **value alternative**: `name:Type` sets the payload
  type (a tuple of types is written as `:Tuple(...)`), `name` without a type — an alternative without a payload.

```python
Data  ::= (i=42, s="text",):Variant;                 # type-level constants: Data.i, Data.s, count()
Shape ::= (Circle:Tuple(:Float64), Rect:Tuple(:Float64, :Float64), Empty,):Variant;
```

A variant value is created **explicitly** by calling an alternative (the only creation path; there is no
implicit binding):

```python
s:Shape := Shape.Circle(1.5);      # alternative Circle with payload 1.5
e:Shape := Shape.Empty;            # bare alternative (no payload)
```

Payload extraction — from a value by the alternative name (tuple destructuring is ordinary):

```python
r := s.Circle;                     # for Circle:Tuple(:Float64): r : Tuple(:Float64)
w, h := s.Rect;                    # destructuring of the payload tuple
```

Matching the active alternative — the `~` operator (comparison **by alternative index**, no RTTI):

```python
match(s) ~ {
    case(Shape.Circle) { ... };
    case(Shape.Rect)   { ... };
    case(Shape.Empty)  { ... };
    default            { ... };
};
```

Printing a value with a format string (`@print("{}", s)`) outputs the **name of the active alternative**.
The classic `count()` method is the number of alternatives. Erroneous forms are diagnosed as errors (no
silent behaviour): a payload alternative used as a constructor without arguments, extracting a payload
from a bare alternative, using a constant member (`name=value`) as a constructor.
