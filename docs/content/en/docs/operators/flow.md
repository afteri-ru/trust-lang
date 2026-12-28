---
title: Conditions and loops
tags: [operators, control-flow]
weight: 30
---

Base *TrustLang* syntax has no keywords. Condition and loop operators are written with a construct
that matches the mathematical "implies" — two dashes and an angle bracket `-->`.
Below the construct is shown in both forms — as a DSL macro and in the base syntax (on the two notations see [Macros and DSL](../syntax/macros/)):

<table>
<tr><th>DSL macros</th><th>Base syntax</th></tr>
<tr><td><pre><code>if( condition1 ) {
    action1
} else if( condition2 ) action2
else {
    action_otherwise
};</code></pre></td><td><pre><code>[ condition1 ] --&gt; { action1 },
[ condition2 ] --&gt; action2,
[ ... ] --&gt; { action_otherwise };
</code></pre></td></tr>
</table>

For all operators **termination with `;`** is mandatory, including after the last block `};`.

**A condition must be a logical value** or have an explicit notation with a DECLARED conversion to `Bool()`.
**`std::optional<T>` is not an implicit logical value:** a bare `if (opt)` is a compilation error, and the presence check must be done EXPLICITLY — `if (!!opt)`, `if (opt.has_value())` or `if (:Bool(opt))`.

Loops use the `<->` operator (in the base notation) or the macros `while`/`dowhile`
(in DSL). The condition is likewise written in square brackets, and depending on the relative placement of the condition and
the body the loop can be written with a precondition (`while`) or with a postcondition (`do while`). Equivalent forms:

<table>
<tr><th>DSL macros</th><th>Base syntax</th></tr>
<tr><td><pre><code>while( cond ) {
    loop body
};</code></pre></td><td><pre><code>[ cond ] &lt;-&gt; {
    loop body
};</code></pre></td></tr>
<tr><td><pre><code>{
    loop body
} dowhile( cond );   # postcondition</code></pre>
</td><td><pre><code>{
    loop body
} &lt;-&gt; [ cond ];   # postcondition</code></pre></td></tr>
<tr><td><pre><code>while( cond ) {
    ...
} else {
    ...    # if cond == false on entry
};</code></pre></td><td><pre><code>[ cond ] &lt;-&gt; {
    ...
}, [ ... ] --&gt; {
    ...    # else branch
};
</code></pre></td></tr>
</table>

A loop with a precondition (`while`) supports an `else` branch, which runs if the loop entry condition was never satisfied.

**Note:** this behaviour differs from the similar construct in Python, where the `else` section always runs except when the loop is exited by `break`.

## Conditional expression `iif` (a replacement for the ternary `?:`) {#iif}

To choose one of two values in an expression, use the macro `iif(cond, if_true, if_false)`:

```trust
y : Int32 := iif(x > 0, 10, 20);
```

The branches are evaluated **lazily**: in C++ this is `cond ? if_true : if_false`, so side effects of the unchosen branch do not happen.

## Compile-time branch (`if constexpr`) {#if-constexpr}

The `@[comptime@]` attribute before the `-->` marker marks a branch computable at compile time:
the condition must be constant, and C++ emits `if constexpr (...)`.
You can also use the C++-familiar form with the keyword **`constexpr`**:

<table>
<tr><th>DSL macros</th><th>Base syntax</th></tr>
<tr><td><pre><code> if constexpr (cond) {
    ...;
} else if constexpr (cond) {
    ...;
};</code></pre></td><td><pre><code>[ true ] @[comptime@] --&gt; {
    ...;
}, [ ... ] --&gt; {
    ...;
};
</code></pre></td></tr>
</table>

## Compile-time branch by EVALUATION TIME (`if consteval`) {#if-consteval}

A condition branch that runs only when the current evaluation happens during compilation (C++ `if consteval`)
is written with the "no condition" marker `_` and the same `comptime` attribute and is allowed only inside a function:

<table>
<tr><th>DSL macros</th><th>Base syntax</th></tr>
<tr><td><pre><code>
if consteval {
    fast();
} else {
    generic();
};
</code></pre></td><td><pre><code>
[ _ ] @[comptime@] --&gt; {
    fast();
}, [ ... ] --&gt; {
    generic();
};
</code></pre></td></tr>
</table>

## Local declarations in a condition {#local-init}

In the condition parentheses, before the final condition, local declarations in C++ style
`if (init; cond)` can be given; the declared variable is visible in the condition and in the body of the statement (as in C++:
in `if` — also in the nested `else` chain; in `while` — also in `else`; in `match` — in all branches):

```trust
[ loc := value(); loc ] --> { ... };     # if
[ loc := next(); loc ] <-> { ... };      # while (precondition)
[ loc := parse(); loc ] == { ... };      # match
```

Only the `:=` declaration is allowed (the type is inferred; an explicit type is set by the initializer:
`:Int32(expr)` or a literal `5:Int32`). Several declarations are separated by `;`
(`if(a := 1; b := 2; a < b)`) — this is a TrustLang extension over C++, where the init-statement is
one statement.

## Collection iteration (foreach) {#foreach}

There is no separate `foreach` loop in DSL. It is implemented by a loop with element destructuring and
source modification (the list unpack operator). Example of summing dictionary elements:

```trust
summa := 0;
dict := (1,2,3,4,5,);
while( dict ){          # loop condition — while dict has data
    # unpack: the first element goes to item, the dict... suffix — the rest
    item, dict... := ... dict;
    summa += item;      # accumulate the sum
};
```

## Pattern matching (match) {#match}

The expression evaluation operator (`match`) is a rough analogue of *switch*/*match* operators in other
languages. It is written as the construct `[ expression ] OP { ... }` (base syntax) or the `match` macro
(DSL), whose body lists condition branches. `OP` is one of the comparison/check operators:
`==`, `===`, `~`, `~~`, `~~~`, `<~`, `<~~`. Equivalent forms:

<table>
<tr><th>DSL macros</th><th>Base syntax</th></tr>
<tr><td><pre><code>match( $var ) == {
    case( 1 ) { code };
    case( 1, 2 ) { code };
    default { code default };
};</code></pre></td><td><pre><code>[ $var ] == {
    [1] --&gt; { code };             # $var == 1
    [1, 2] --&gt; { code };          # ($var == 1 || $var == 2)
    [...] --&gt; { code default };   # otherwise
};
</code></pre></td></tr>
</table>

Although the operator looks like pattern matching, in fact it is shorthand for a
multiple comparison operator: any operators that are valid in expressions can be used as the evaluation operator:

- `==` — equality with type conversion;
- `===` — exact equality;
- `~` — type check (nominal: the given type or its descendant);
- `~~` — fields: the value has all fields of the pattern type (field types exact);
- `~~~` — fields: the value has exactly the fields of the pattern type;
- `<~` — interface: the value has all public methods of the pattern class;
- `<~~` — interface: the value has exactly those methods (exact signatures).

Type-check operator branches are matched by the value TYPE, not by value:

```trust
d := :Dog;
match( d ) ~ {
    case(:Animal) { ... };   # d: Dog() -> Dog is a descendant of Animal
    default { ... };
};
match( d ) ~~ {
    case(:Animal) { ... };   # Dog has all fields of Animal (field types exact)
    case(:Dog) { ... };      # exactly the fields of Dog: for `~~~`
    default { ... };
};

```

Type comparison operators are described [in the type system](/en/docs/types/constraints/).

## Overriding the comparison function (attribute `@[matcher("fn")@]`) {#matcher}

If comparison by value does not boil down to `==` (for example, matching a string against a regular expression),
the `match` comparison function can be overridden with the attribute `@[matcher("fn")@]`, where `fn` is a previously
declared predicate function with the signature `bool fn(T_value, T_pattern)`. In each branch, instead of the comparison
`(value == pattern)` the predicate `fn(value, pattern)` is called; the scrutinee expression
is computed once into a temporary variable. With a matcher, branches are always generated as an
`if/else` chain (`switch` is not applicable — the pattern need not be a constant).

```trust

func matches_regex(value():std::string, pattern:std::string):Bool { ... };

$s := "foobar";
match( $s ) @[matcher("matches_regex")@] == {
    case("^foo") { ... };
    case("bar$", "baz") { ... };
    default { ... };
};
```
