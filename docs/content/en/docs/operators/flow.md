---
title: Conditions and loops
tags: [operators, control-flow]
weight: 30
---

In *TrustLang* there is no `if` keyword: a condition is checked by a construct that in meaning corresponds to
the mathematical "follows" — two dashes and an angle bracket `-->`. The notation is easily combined into chains for
checking several conditions of the "else if" kind. Below the construct is shown in both forms — the DSL macro
and the base syntax (about the two notation forms see [Macros and DSL](../syntax/macros/)):

<table>
<tr><th>DSL macros</th><th>Base syntax</th></tr>
<tr><td><pre><code>@if( condition1 ) {
    action1
} @elif( condition2 ) action2
@else {
    action_otherwise
};</code></pre></td><td><pre><code>[ condition1 ] --&gt; { action1 },
[ condition2 ] --&gt; action2,
[ ... ] --&gt; { action_otherwise };
</code></pre></td></tr>
</table>

To write loops, the operator `<->` is used (in the base notation) or the macros `@while`/`@dowhile`
(in DSL). The condition is written in square brackets; depending on the relative position of the condition and the
body, a loop can be a precondition loop (`while`) or a postcondition loop (`do while`). Equivalent forms:

<table>
<tr><th>DSL macros</th><th>Base syntax</th></tr>
<tr><td><pre><code>@while( cond ) {
    loop body
};</code></pre></td><td><pre><code>[ cond ] &lt;-&gt; {
    loop body
};</code></pre></td></tr>
<tr><td><pre><code>{
    loop body
} @dowhile( cond );   # postcondition</code></pre>
</td><td><pre><code>{
    loop body
} &lt;-&gt; [ cond ];   # postcondition</code></pre></td></tr>
<tr><td><pre><code>@while( cond ) {
    ...
} @else {
    ...    # if cond == false at entry
};</code></pre></td><td><pre><code>[ cond ] &lt;-&gt; {
    ...
}, [ ... ] --&gt; {
    ...    # else branch
};
</code></pre></td></tr>
</table>

The precondition loop (`while`) supports an `else` branch, which is executed if the loop entry condition
was never fulfilled.

> **Note:** this differs from the analogous construct in Python, where the `else` section is always executed,
> except when the loop is exited by `break`.

## Local declarations in a condition

A condition bracket may contain local declarations before the final condition, in the style of C++
`if (init; cond)`; the declared variable is visible in the condition and in the operator body (as in
C++: in `if` also in the nested `else` chain; in `while` also in `else`; in `match` in all branches):

```trust
[ loc := value(); loc ] --> { ... };     # if
[ loc := next(); loc ] <-> { ... };      # while (precondition)
[ loc := parse(); loc ] == { ... };      # match
```

Only declaring assignment `:=` is allowed (type is inferred; an explicit type is given by the
initializer: `:Int32(expr)` or a literal `5:Int32`). Several declarations are written with `;`
between them (`[a := 1; b := 2; a < b]`) — this is a TrustLang extension over C++, whose
init-statement is a single statement. The C++-style comma form (`a := 1, b := 2`) is not used: it
conflicts with arguments/array elements, and a typed declarator `x : T := ...` conflicts with typed
elements `[a:T, b:T]`. The `do-while` postcondition takes no declarations. **Status:** init-conditions
are implemented (AST/semantic/codegen). `$^` in an init-condition or its condition is forbidden: store
the value in a separate variable and use that variable in the condition.

## Iterating over collections (foreach)

The `foreach` loop has no separate DSL keyword — it is implemented by a loop with element destructuring and
mutation of the source (the list expansion operator). An example of summing the elements of a dictionary:

> **Note:** there is no separate `foreach` syntactic construct; the example below is an illustrative
> pattern built from existing operators, not a separate implementation guarantee.

```python
summa := 0;
dict := (1,2,3,4,5,);
[ dict ] <-> {          # loop condition — while there is data in dict
    # unpacking: the first element goes to item, the suffix dict... — the rest
    item, dict... := ... dict;
    summa += item;      # accumulating the sum
};
```

## Pattern matching (match)

The expression evaluation operator (`match`) is an approximate analog of the *switch*/*match* operators in other
languages. It is specified by the construct `[ expression ] OP { ... }` (base syntax) or the macro `@match`
(DSL), whose body lists condition branches. `OP` is one of the comparison/check operators:
`==`, `===`, `~`, `~~`, `~~~`, `<~`, `<~~`. Equivalent forms:

<table>
<tr><th>DSL macros</th><th>Base syntax</th></tr>
<tr><td><pre><code>@match( $var ) == {
    @case( 1 ) { code };
    @case( 1, 2 ) { code };
    @default { code default };
};</code></pre></td><td><pre><code>[ $var ] == {
    [1] --&gt; { code };             # $var == 1
    [1, 2] --&gt; { code };          # ($var == 1 || $var == 2)
    [...] --&gt; { code default };   # otherwise
};</code></pre></td></tr>
</table>

Although the operator looks externally like pattern matching, in essence it is a short notation
of a multiple comparison operator: the same operators as in expressions can be used as the evaluation
operator:

- `==` — equality with type casting;
- `===` — exact equality;
- `~` — type check (nominal: the given type or its descendant);
- `~~` — fields: the value has all fields of the type sample (field types are exact);
- `~~~` — fields: the value has exactly the fields of the type sample;
- `<~` — interface: the value has all public methods of the class sample;
- `<~~` — interface: the value has exactly these methods (exact signatures).

These are the same glyphs as in expressions: one "subject × strength" family. The value is always written
in `[...]`. The `!=`, `!==`, `<=` operators are forbidden in `match`.

Type-check branches are matched by the TYPE of the value, not by its value:

```python
d := :Dog();
@match( d ) ~ {
    @case(:Animal) { ... };   # d: Dog -> Dog is a descendant of Animal
    @default { ... };
};
@match( d ) ~~ {
    @case(:Animal) { ... };   # Dog has all fields of Animal (exact field types)
    @case(:Dog) { ... };      # exactly the fields of Dog: use `~~~`
    @default { ... };
};
```

For `~~`/`~~~` the requirements are taken from the FIELDS of the sample: either a type sample (`[:Dog]`)
or a dictionary sample (`[ (age=_,) ]`, `[ (n: Int32,) ]`). `~~`/`~~~` are **compile-time only**: on a
polymorphic/erased type an explicit compilation error is issued (there are no runtime fields). `<~`/`<~~`
are folded statically via `MethodTable`; the dynamic form (polymorphic/erased type) uses a generated
method/witness table (nominal trust types and `:Any`); native/unsupported types are an error;
`-fno-method-tables` disables the dynamic form. `~` on a non-polymorphic static type is folded
statically; on a polymorphic/native C++ type it is checked at runtime (`dynamic_cast`, subtypes), and when
the static type is already a descendant of the sample the branch is statically true. **On a value
(`std::variant`): for a set-value (see [Sets of allowed types](../types/funcs/#type-set-value)) it uses
`std::holds_alternative<T>`, for a `:Variant` value it compares the active alternative index
(`std::variant::index`)** — no RTTI and no overhead. **On an `:Any` value** the carrier remembers the
**trust type of the assigned value** and `~` checks exactly that type: numbers by width (`Int8` matches `:Int32`,
but not the other way round), nominal types by subtyping; C++ `typeid` is not used. When the trust type of the
value was not recorded (the value came from the runtime/foreign code), the check falls back to the dynamic C++
type. `match` uses the
same check plan as expressions: statically folded branches emit no runtime code, dynamic branches use the
same runtime check. A type name from a string variable is an opt-in `-freflection` feature (canonical
full name).

## Overriding the comparison function (attribute `@[matcher("fn")@]`)

If value comparison does not reduce to `==` (for example, matching a string against a regular expression),
the comparison function of `match` can be overridden with the attribute `@[matcher("fn")@]`, where `fn` is a
previously declared predicate function with the signature `bool fn(T_value, T_pattern)`. In each branch, instead of the
comparison `(value == pattern)`, the predicate `fn(value, pattern)` is called; the checked expression (scrutinee)
is evaluated once into a temporary variable. With a given matcher, the branches are always generated as an
`if/else` chain (the `switch` operator is not applicable — the pattern is not required to be a constant).

The attribute is placed between the value and the operator (in the "raw" form, since the `@match` macro requires the operator
immediately after itself):

```python
@func matches_regex(value:StrChar, pattern:StrChar):Bool { ... };
$s := "foobar";
[ $s ] @[matcher("matches_regex")@] == {
    @case("^foo") { ... };
    @case("bar$", "baz") { ... };
    @default { ... };
};
```

The semantics verifies that `fn` is a declared predicate function with exactly two parameters and a boolean
(Bool) return. The `@[matcher@]` attribute is incompatible with matching by type (`~`/`~~`/`~~~`; and also `<~`/`<~~`, because matcher overrides value comparison).

