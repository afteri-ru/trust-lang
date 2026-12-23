---
title: Conditions and loops
tags: [operators, control-flow]
weight: 30
---

In *TrustLang* there is no `if` keyword: a condition is checked by a construct that in meaning corresponds to
the mathematical "follows" — two dashes and an angle bracket `-->`. The notation is easily combined into chains for
checking several conditions (`elif`; C++-style `else if` is also accepted). Below the construct is shown in both forms — the DSL macro
and the base syntax (about the two notation forms see [Macros and DSL](../syntax/macros/)):

<table>
<tr><th>DSL macros</th><th>Base syntax</th></tr>
<tr><td><pre><code>if( condition1 ) {
    action1
} elif( condition2 ) action2
else {
    action_otherwise
};</code></pre></td><td><pre><code>[ condition1 ] --&gt; { action1 },
[ condition2 ] --&gt; action2,
[ ... ] --&gt; { action_otherwise };
</code></pre></td></tr>
</table>

> **Terminating `;`.** `if`/`elif`/`else`, `while`/`dowhile`/`loop`, `match`, `try` are statements and
> must be terminated with `;` (including `};` after the final block). A namespace block `ns:: { ... }`
> is also terminated with `};`.

> **A condition must carry a logical value.** `if`/`while`/`do-while` accept `:Bool`, a value with its
> own logic (number/char — "non-zero", string — non-empty, `:Any` — runtime,
> containers/native types — their own C++ bool) or a trust class/record with a DECLARED `Bool()`
> conversion. **`Optional` is not an implicit logical value():** a bare `if (opt)` is a compilation error,
> presence must be tested EXPLICITLY — `if (!!opt)`, `if (opt.has_value())` or `if (:Bool(opt))` (the
> `Optional`→bool conversion itself is allowed and is performed by the `!` operator). There is no
> mechanical conversion to a NONEXISTENT logical value(): a trust class/record without `Bool()` used as a
> condition is also an error. The flag is produced BY the operator/type itself (comparisons, `!`, the
> checks `~`/`~~`/`<~`/`<~~` return `:Bool`), not by the place that uses its result: for example,
> `x ~> :T` yields a value of type `T` without `Bool()` and is not allowed as a condition.

To write loops, the operator `<->` is used (in the base notation) or the macros `while`/`dowhile`
(in DSL). The condition is written in square brackets; depending on the relative position of the condition and the
body, a loop can be a precondition loop (`while`) or a postcondition loop (`do while`). Equivalent forms:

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

## Conditional expression `iif` (ternary `?:` replacement)

To select one of two values inside an expression, use the `iif(cond, if_true, if_false)` macro:

```trust
y : Int32 := iif(x > 0, 10, 20);
```

Branches are evaluated **lazily**: in C++ this is `cond ? if_true : if_false`, so side effects of the
unchosen branch are not executed (unlike an ordinary function call). The condition follows the same
rules as `if`/`while` (in particular, `Optional` cannot be used implicitly), and the branches must have
a compatible common type; `Void` branches and incompatible types are semantic errors. The `?:` operator
does not exist in the language syntax.

A block `{ ... }` is a **statement**, not an expression: using it in a value position (`x := { ... }`)
is diagnosed; use `$^` to obtain a block's value (see [Object naming](../syntax/naming/)).

## Compile-time branch (`if constexpr`)

The attribute `@[comptime@]` before the `-->` marker marks a branch evaluated at compile time: the
condition must be a constant, and C++ generates `if constexpr (...)` (the untaken branch is discarded
there). The familiar spelling is the **`constexpr`** keyword, a macro alias of the same
`@[comptime@]` attribute:

<table>
<tr><th>Keyword / base syntax</th><th>Attribute form</th></tr>
<tr><td><pre><code>[ true ] constexpr --&gt; {
    fast;
}, [ ... ] --&gt; {
    generic;
};</code></pre></td><td><pre><code>[ true ] @[comptime@] --&gt; {
    fast;
}, [ ... ] --&gt; {
    generic;
};</code></pre></td></tr>
</table>

`comptime` is a single attribute on the computation-time axis: depending on context it projects to
`consteval`/`constexpr`/`constinit`, and on an `if` branch to C++ `if constexpr`. `constexpr` renames
nothing: it is just a new macro alias of the `comptime` attribute for familiar spelling. Constant-ness
is checked by C++ at instantiation; the Trust compiler conservatively analyzes both branches (stricter
than C++ discarding), so an invalid discarded branch is never accepted silently.

## Compile-time-context branch (`if consteval`)

A branch executed only when the current evaluation is a compilation one (C++ `if consteval`). The
construct has no condition: the "no condition" marker is `_` (`:None`). It is the same `comptime`
attribute; the difference from `if constexpr` is the absence of a condition. It is allowed only
inside a function:

```python
if consteval {
    fast();
} else {
    generic();
};
```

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
are implemented (AST/semantic/compiler). `$^` in an init-condition or its condition is forbidden: store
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
languages. It is specified by the construct `[ expression ] OP { ... }` (base syntax) or the macro `match`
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

For an enumeration (`:Enum`/`:CEnum`), a value `match` (`==`/`===`) **without a `default` branch** that
does not cover all members produces an **error** (diagnostic `-Wenum-match-not-exhaustive`, enabled by
default, silenced with `-Wenum-match-not-exhaustive=ignore`); the message lists the uncovered members.
If any branch is not a direct enum member (a computed value), completeness is not provable and the missing
`default` is diagnosed as well (fail-closed).

Type-check branches are matched by the TYPE of the value, not by its value():

```python
d := :Dog;
match( d ) ~ {
    case(:Animal) { ... };   # d: Dog() -> Dog is a descendant of Animal
    default { ... };
};
match( d ) ~~ {
    case(:Animal) { ... };   # Dog has all fields of Animal (exact field types)
    case(:Dog) { ... };      # exactly the fields of Dog: use `~~~`
    default { ... };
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

### Narrowing in a `case(x:T)` branch and type-match exhaustiveness

In a `~`-match a branch may bind a name with the narrowed type: `case( d:Derived ) { ... }` (base form —
`[ d:Derived ] --> { ... }`). Inside the branch body `d` has the static type `Derived` (a reference/pointer/handle
depending on the source kind), so `Derived` members and methods are available without an explicit `~>` cast.
The type check and the typed access are **one** runtime check in the branch condition (`dynamic_cast` for a
value/reference, a null-safe `dynamic_cast` for `ptr`, `dynamic_pointer_cast` for `shared`, `std::get_if` for a
set-value); there is no second cast and no throw path. Restrictions: a binding is allowed only for `~`, only in a
branch with a SINGLE nominal pattern; the source is a value/reference/`ptr`/`shared` (not `:Any`); for `ptr`/`shared`
the binding keeps the reference kind (`T&`/`shared<T>`), for a value/reference it is a `const T&` reference (or `T&`
for a non-const reference source). Unsupported forms are explicit compilation errors.

**Type-match exhaustiveness** (without a `default`/`:Any` branch) is checked statically (diagnostic
`type-match-not-exhaustive`, an error by default, silenced with `-Wtype-match-not-exhaustive=ignore`):
- a closed trust hierarchy — all its descendants (including the type itself) are enumerated; each must be covered
  by a type pattern (a subtype of the sample), otherwise the uncovered types are listed in the message;
- for a set-value (`:A + :B`) and a `:Variant` value — all alternatives must be covered;
- an open hierarchy (native base/`::-` import), an erased `:Any`, a type parameter and interface/structural checks
  (`<~`/`<~~`/`~~`/`~~~`) — require an explicit `default` or `:Any` branch;
- the `:Any` sample in a nominal `~`-match is a **catch-all** (always true for a non-`:Any` scrutinee; for an
  `:Any` scrutinee it means "a value is present").
For enums and variants without `default`, full coverage of members/alternatives is required.

## Overriding the comparison function (attribute `@[matcher("fn")@]`)

If value comparison does not reduce to `==` (for example, matching a string against a regular expression),
the comparison function of `match` can be overridden with the attribute `@[matcher("fn")@]`, where `fn` is a
previously declared predicate function with the signature `bool fn(T_value, T_pattern)`. In each branch, instead of the
comparison `(value == pattern)`, the predicate `fn(value, pattern)` is called; the checked expression (scrutinee)
is evaluated once into a temporary variable. With a given matcher, the branches are always generated as an
`if/else` chain (the `switch` operator is not applicable — the pattern is not required to be a constant).

The attribute is placed between the value and the operator (in the "raw" form, since the `match` macro requires the operator
immediately after itself):

```python
func matches_regex(value():StrChar, pattern:StrChar):Bool { ... };
$s := "foobar";
[ $s ] @[matcher("matches_regex")@] == {
    case("^foo") { ... };
    case("bar$", "baz") { ... };
    default { ... };
};
```

The semantics verifies that `fn` is a declared predicate function with exactly two parameters and a boolean
(Bool) return. The `@[matcher@]` attribute is incompatible with matching by type (`~`/`~~`/`~~~`; and also `<~`/`<~~`, because matcher overrides value comparison).



## `switch` as `match` sugar {#switch}

Keyword `switch(x) { ... }` is a deprecated keyword macro over `match(x) ==`: branches are written as
`case(v) { ... }` and `default { ... }` (same semantics and no fallthrough as `match`).
The C-style `case v:` form is not supported. Using it generates a warning (`-Wpragma-warning`);
prefer writing `match` directly.
