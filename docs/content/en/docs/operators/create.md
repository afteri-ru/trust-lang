---
title: Object creation and assignment
tags: [operators, types, assign]
description: >
    Object creation and assignment operators, destructuring
weight: 10
---

<!--
##### Object scope != object lifetime {#important}
An object *name* always exists, even when the object itself has not been created physically yet.
The scope of a *name* is determined by its placement in the program code (code block, namespace, file, etc.).
An object may exist but be unreachable from the current scope, for example shadowed by another object with the same name.

The lifetime of a local/automatic (i.e. temporary) object is always limited to the scope of the current code block,
while the lifetime of a static object is limited to the lifetime of the file in which it is defined, or the lifetime of the program if the object is global.
But *the initialization of the initial value of a static object* happens according to the executed program code
(i.e. when the code with the creation operator of the static object runs).
-->
### Object creation {#create}

Several operators are used to create objects in *TrustLang*:

- "**:=**" — creates an **object** (a variable or a function) in the current scope.
- "**::=**" — creates a new **type** in the current scope.
- "**:-**" — declares an alias for an existing **object**.
- "**::-**" — declares an alias of an existing **type**:

### Declaration, definition and alias {#declaration-vs-alias}

| Form | What it creates | Type | Value / body | C++ entity |
|---|---|---|---|---|
| `x:Type := expr;` | object `x` of type `Type` | `Type` | **initial value `expr`** | variable definition |
| `x := expr;` | variable with automatic type inference | inferred (e.g. `Int8` for `5`) | initial value `expr` | variable definition |
| `x:Type := ...;` | forward declaration of `x` + type | `Type` | no value and no storage | `extern` declaration |
| `f(a:Int32):Int32 := { … };` | function | `(Int32):Int32` | body | function definition |
| `f(a:Int32):Int32 := ...;` | function | `(Int32):Int32` | no definition | prototype |
| `f(a:Int32):Int32 := g ...;` | function (own identity) | `(Int32):Int32` | implementation — at the trust target | body via target |
| `f(x:Float64):Float64 := %std::sqrt...;` | trust name of a function | `(Float64):Float64` | native binding (import) | external symbol, not generated |
| `f :- target;`, `alias target as f;` | **nothing** | — | second name of the target | **not generated** |
| `:A ::= :Class{ … };` | new nominal type | — | — | new type (`Nominal` wrapper) |
| `:A ::= :Class ...;` | forward declaration of a type | — | — | incomplete type (forward) |
| `:A ::- :Int32;` | second name of a type (one `type`) | — | — | not generated |
| `field := ...;` | — | — | — | **forbidden**: a data member cannot be forward-declared |

Rule: **the `:=` operator never creates an alias**; an alias is declared only by `:-`/`alias`
(name) and `::-` (type). A forward declaration must be defined in the same file
(see [Module interface](../syntax/hierarchy/#module-interface)); a class field has no forward
declaration (see [Classes and structures](../types/class/)).

### Assigning a new value {#assign}

The "**=**" operator assigns a new value to already existing objects.
If no object with the given name exists, a *compilation* error occurs.
<!--
~~If a [function](/en/docs/types/funcs/) or a [class method](/en/docs/types/class/) is redefined,
the old value is not *deleted*, but a stack of overridden names is created (a kind of virtual-name table of compile time),
and the old (previous) object can be reached from the new function via the system name "**$$**".*~~
-->

#### Walrus (declaration-expression) {#walrus}

`(name := expr)` declares `name` right inside an expression: the subexpression value equals the value of `name`,
and the declared `name` is visible further in the current block (the declaration is hoisted to the top of the block):

```trust
r := (n := len(x)) + n;   # n declared; r = len(x) + n
```

Outside supported positions (for example, in an `if`/`while` condition) walrus is not expanded and gives
an explicit compilation error.

#### Value swap operator {#swap}

The "**:=:**" operator (swap) does not create new variables, it only exchanges their values.
The variables must have the same/compatible data types, or the type **`:None`**, i.e. **"`_`"**.
It is used to implement the copy-and-swap idiom, since the operator cannot fail.

In the current implementation `:=:` is a swap/move intrinsic (used as a statement; the result is
`void`): `a :=: b` expands to `std::swap(a, b)` (the types must be compatible, not necessarily
references; swapping incompatible types is an error with a diagnostic); the form `var :=: _` moves the value
into discard: the move is performed FOR REAL (a temporary is materialised and immediately destroyed),
so `var` stays in a moved-from state, and for owning references (`unique`/`shared`) the resource is
released.
See also ["Reference types"](../safety/memory/).

#### Element append operator {#append}

The "**[]=**" operator is an analogue of `push_back`: it adds a new element to the container on the left, growing its size by one.
General rule: `X []= v` is equivalent to `X.push_back(v)`.

- For a **dictionary** (`Dict`, including positional "arrays") an unnamed append adds a positional element: `d []= 999`.
- For **strings** it adds a character/string: `s []= 'd'` → `s.append("d")`.
- The right operand of the operator must be compatible with the element type of the left operand
  (string width: narrow `'...'` / wide `"..."` must match the type of the string container).
- Nested LHS (`d['x'] []= v`, `d[0] []= v`, `d.field []= v`) — not implemented yet (compilation error).
- **Dictionary merge** through the unpack operator `...`: `d []= ... dict2` or `d []= ... (a=1, b=2,)`
  adds **all elements** of the operand dictionary to the target (an analogue of `extend`/`update`); the target size grows
  by the number of elements (for a literal and a dictionary of known size this is checked statically).

```trust
    d := (1, two=2,);
    d []= 999;        # add a positional element -> size 3
    d []= "x";        # add one more element
    d []= ... (a=100, b=200,);  # literal merge -> size 5 (a and b added)
    d2 := (three=3, 4,);
    d []= ... d2;     # dictionary-variable merge -> size 7

    s := "abc";
    s []= "d";        # the string became "abcd"
    @print("{}", s);   # > abcd
```

Adding a **named** dictionary element is done by the assignment operator `d[name] = value` (set/add by key).

*For example, when defining the class `:NewClass2`:*
```trust
    :NewClass ::= :Class{       # Base class
        field1:Int32 := 1;      # class field
        field2:Int32 := 2;      # class field
        method1():Void := {};   # method
    };

    :NewClass2 ::= :NewClass{   # inheritance
        field2:Int32 := 2;      # field2 of the base class
        method1():Void := {};   # method override
    };
```

```trust
    $var := 99; # Create a temporary variable $var
    {
        $var := 100; # A new variable shadows the outer $var
        @print("{}", $var)    # > 100
    }
    @print("{}", $var)    # > 99
```

### Assigning a value to several variables at once and the dictionary unpack operator {#expand}
*TrustLang* supports assigning a value to several variables at once,
which must be listed comma-separated to the left of the assignment operator.

On the right of the assignment operator there can be only one value,
and to swap the values of two variables, instead of `a,b = b,a;`
you need the [swap](#swap) operator:
```trust
    a :=: b;
```

The right operand of the assignment operator may be the dictionary unpack operator **...** (an ellipsis),
which can also be used when passing arguments to a function.

<!--
## Filling and repeating values {#comprehensions}

The **closing ellipsis** family in a value list. It is allowed only as the last element and
works uniformly in two positions:

- **array literal/construct** — the number of positions sets the sized type (`Int32[N]`);
- **call arguments** — the number of positions equals the number of parameters of the callee (the same for **functions
  and methods**: `obj.method(1, ... 2 ...)`).

Forms:

- `... expr ...` — fill the remaining positions with the value `expr`, **re-evaluating** it for every position:
  ```trust
      v:Int32[10] := [2, 3, ... 42 ...,];   # [2, 3, 42, 42, 42, 42, 42, 42, 42, 42]
      b:Int32[8]  := [1, ... next ...,];  # next is called for every position

      func sum(a:Int32, b:Int32, c:Int32):Int32 { return a + b + c; };
      sum(5, ... 7 ...);                    # sum(5, 7, 7) = 19
  ```
- `...` (without an operand) — cyclically repeat **all previous** values up to the known number of
  positions (an incomplete last cycle is truncated):
  ```trust
      a:Int32[4] := [1, 2, ...,];           # [1, 2, 1, 2]
      w:Int32[8] := [1, 2, 3, ...,];        # [1, 2, 3, 1, 2, 3, 1, 2]
  ```

The list expansion is done by the compiler (the number of positions is known from the target type/signature), so
the operator does not affect C++ generation — the generated code contains an ordinary list of values.

Compilation errors: the number of positions is unknown (the literal has no sized target type,
the callee is variadic or its signature is unknown); the ellipsis is not last; explicit elements
exceed the number of positions; there is nothing to repeat (`...` without previous values); the operand type is incompatible with
the target position.

Filling data when creating sized tensors and the range/dictionary expansion operators
(`...`) during initialization and argument passing are described in
[Ranges, arrays and tensors](../types/containers/).

-->
