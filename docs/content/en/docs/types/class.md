---
title: Classes and structures
weight: 5
tags: [types, oop, collections]
description: Classes, structures, inheritance and C++ interop
---

The compound types `:Struct` and `:Class` describe data types with named fields and methods.
The set of fields is fixed at compile time and can be extended in descendants.
Both types are generated as a C++ `struct`, but `:Struct` is checked for triviality (POD),
whereas `:Class` may contain virtual functions and non-trivial data types.

## Brief {#brief}

- type declaration — `Name ::= :Class{ ... };`, its members — by the `:=` operator;
- fields and methods can be `public`/`protected`/`private` (the markers `::`, `_::`, `__::`);
- inheritance, virtual methods and operator overloading are supported;
- a class can be extended with new methods without [changing the source definition](/en/docs/types/native/#native-class-member-impl);
- the generated C++ `struct` is directly available to C++ code, and native C++ classes — to TrustLang code (C++ ABI).

## Minimal example {#example}

```trust
Point  ::= :Struct{ x:Int32 := _; y:Int32 := _; };                 # POD structure
Animal ::= :Class{
    name:Int32 := 0;
    speak():Int32 := { return 1; };
};
Dog ::= :Animal{ age:Int32 := _; };                               # inheritance

p := :Point(.x=1, .y=2);        # named field initialization
```

```trust
a := :Dog();
a.speak();                       # method call
```

## Declaration, fields and methods {#members}

```trust
Animal ::= :Class{ name:Int32 := 0; speak():Int32 := { return 1; }; };
Node   ::= :Class{ next : @[reftype("shared")@] Node := _; };     # self-reference is allowed
```

- `field:Type := value` — a field with a default value; `field:Type := _` — without a value;
- `member() := ...` — a forward declaration of a method that must be defined later;
- static members are addressed as `Type::Name`;
- forward declaration of a type — `Name ::= :Class ...;` (incomplete type).

### Nested types {#nested-types}

Classes can contain nested types. A type is given with a leading `:` and the type creation operator is used.
Inside the class a nested type is addressed by its short name, outside by the full one — `Class::Type`:

```trust
Expression ::= :Class{
    :Type ::= (NONE=0, BOOLEAN=1,):Enum;   # outside: Expression::Type
    kind:Type := Type.NONE;                # inside the body — short name
};
k := Expression::Type.BOOLEAN;
```

## Inheritance and visibility {#inheritance-access}

The inheritance variant is set by a marker in the base class list (it applies to all following base class names until a new marker).
Visibility of class members uses the same marker in the class body (by default all methods and fields are `public`):

| Marker | C++ / DSL macro name |
|---|---|
| `::` | `public` |
| `_::` | `protected` |
| `__::` | `private` |

```trust
Animal ::= :Class{
    name:Int32 := 1;    # public (default)
    @private;           # from here on — private
    secret:Int32 := 2;
};
```

### Virtual inheritance {#virtual-inheritance}

The `@[virtual@]` attribute before a base enables virtual inheritance (one subobject of the base for the whole
hierarchy, diamond inheritance without ambiguity):

```trust
:Base ::= :Class{ v:Int32 := 7; };
:B ::= @[virtual@] :Base{ };
:C ::= @[virtual@] :Base{ };
:D ::= :B, :C{ };                      # one Base subobject
```

## Constructors and destructors {#constructors}

A constructor is a method named after the class, a destructor is `~Name`; both are translated into a C++ constructor and
destructor and are called automatically:

```trust
Res ::= :Class{
    id:Int32 := _;
    Res(i:Int32) := { id = i; };        # constructor
    ~Res := { };                        # destructor
};
```

## Virtual methods and polymorphism {#virtual}

- `@[virtual@]` — a virtual method (without a body — pure virtual, C++ `= 0`);
- `@[override@]` — overriding a virtual method (name and signature are checked);
- `@[final@]` — forbidding overriding (on a method or on a class).

**Const methods.** A method with `^` / `@[const@]` is a C++ `const` method; only a `@[mutable@]` field may be modified:

```trust
C ::= :Class{
    x : Int32 := 0;
    @[mutable@] cache : Int32 := 0;
    @[const@] get() : Int32 := { return x; };
};
```

## References and ownership {#ownership}

Fields may be reference ones (`shared`/`weak`/`unique`, see [Memory management](../safety/memory/)).
Ownership cycles (including recursion by value) are checked statically, by default — a warning.
A cycle with a `shared` edge is broken through `weak` references.

## Class extension {#class-extension}

A class can be extended with new methods or replace existing members **without changing the source
definition** using a free function in the type's namespace area (`Type:: { ... }`):

```trust
Box ::= :Class { 
    value: Int32 := 0; 
    get(): Int32 := { return value; }; 
};

Box:: {  # Namespace area by class name
    doubled(b: Box): Int32 := { return b.value * 2; };             # a new method
    @[supersede@] get(b: Box): Int32 := { return b.value + 1; };   # member replacement
};

b := :Box();
b.doubled();   # called as a method; the explicit form — Box::doubled(b)
b.get();       # b.value + 1
```

The mechanism can be used for TrustLang classes and for native C++ classes, if they are imported into the program.
Private members remain inaccessible to the extension.

## Operator overloading {#operators}

An operator is declared by a **system name** — a literal (`` `==` ``, `` `[]` ``, `` `()` ``) or its
synonym — a function analogue (`_eq_`, `_getitem_`, `_call_`). In a class body it is a method, at the top level —
a free function.

```trust
Vec ::= :Class{
    x:Int32 := 0;
    y:Int32 := 0;
    _add_(o: Vec): Vec := { return :Vec(.x=x+o.x, .y=y+o.y); };
    _eq_(o: Vec): Bool := { return x == o.x && y == o.y; };
};

v := :Vec(.x=1, .y=2) + :Vec(.x=3, .y=4);   # operator + → _add_
```

## Interaction with C++ {#cpp-interop}

- `:Class`/`:Struct` are generated as a C++ `struct` with public members by default and use the C++ ABI.
- Visibility and inheritance on the C++ side are fully identical to those given in TrustLang.
- **Native C++ classes** are imported as aliases `Class ::- %std::string { ... };`,
  to use an existing C++ class without creating a wrapper class (see [Native types](native/#native-class));
- **Export to C/C++:** functions and static data are published with the `@[export("name")@]` attribute (see [Import and export](native/#export)).
- A ready example (string extension, `@[supersede@]` and C++ ABI export) — in the [playground](/en/playground/?file=supersede).
