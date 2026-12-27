---
title: Functions
weight: 6
tags: [types]
description: Declaration, parameters, lambdas, overloading and C++ interop
---

A function, like any named object, is created with the [object creation operator](../operators/create/).

## Brief {#brief}

- declaration: `f(args): Ret := { ... };` — the return type follows the parameters;
- named and optional parameters: `f(.width=640, .height=480)`;
- overloading is resolved by the compiler, and function names are available to C++ code.

## Minimal example {#example}

```trust
\std();

hello(str:StrChar) := { 
  @print("call: {}\n", str); 
};
add(a:Int32, b:Int32):Int32 := { 
  return a + b; 
};

@main():Int32 := {
    @print("{}\n", add(2, 3));   # > 5
    hello("trust");              # > call: trust
    return 0;
};
```

## Function attributes {#pure}

Function declarations support attributes, some of which can be computed automatically,
for example `@[func_pure@]` or `@[func_const@]`. The compiler **infers automatically** the strongest proven
attribute from the body (including transitive calls) and checks manually set attributes for contradictions.
Such attributes are translated directly into the function definition in C++ code.

## Interaction with C++ {#cpp-interop}

- **Overloading** of functions — several functions with the same name and different signatures can be defined.
The call variant is chosen statically by argument types.
- **Naming:** the C++ name of a function is the TrustLang name as is (C++ ABI).
  The compiler resolves argument type overloading and fixes the choice with explicit type casts.
- **Export:** `@[export("name")@]` publishes a trust implementation to C++ under the given name:
  `@[export("ns::fib")@] fib(n:Int32):Int32 := { ... };` (more in [Import and export](native/#export)).
- **Import of a C/C++ function:** `f(x:Int32):Int32 := %native_name...;` with `@[link]`/`@[include]` (see [Native types](native/#import)).
