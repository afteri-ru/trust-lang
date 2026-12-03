---
title: Return, outcomes and error handling
tags: [operators, errors, control-flow]
weight: 50
---

A sequence of commands (a [code block](../syntax/#block)) can be completed early at any point by a
**control transfer** — a single family of operators. All transfers share one form
`<marker> [value] <marker>` (the value is fenced by the same/paired marker) and differ by the
kind encoded in the symbol notation:

| Kind | Notation | Analog | C++ |
|---|---|---|---|
| return | `\|+\|` / `\|+ value +\|` | `return` | `return` / `co_return` |
| error | `\|-\|` / `\|- value -\|` | `throw` | `throw` |
| loop exit | `\|>\|` | `break` (forward, past the loop) | `break` |
| loop head | `\|<\|` | `continue` (back to the loop head) | `continue` |

- **Synchronous** transfers use the `| |` frame: `+`/`-` carry the polarity (positive/negative),
  `<`/`>` the direction for loop-control transfers; yield `|^| v |^|` also uses the `| |` frame.
- **Coroutine** operations — yield `|^| v |^|` and await `|*| a |*|` (an operation on an
  awaitable/coroutine). Whether a function is a coroutine is defined by its **attribute** `@[coroutine@]`,
  so `return` inside a coroutine function is emitted as `co_return` (there is no separate marker for `co_return`).

A transfer can return a value: `|+ "String" +|` — return a string, `|- err -|` — "throw"
an error (an analog of `throw err`). If no value is specified, the transfer returns nothing
(an empty value).

## Named outcomes: local jump and return {#named}

Named [code blocks](../syntax/#block) can act as local labels for control-flow
transfer. If a namespace/block label is specified before the outcome statement, such a
**named** outcome acts only for the specified block:

- `block |>|` — **break** by the label `block` (exit from the block);
- `block |<|` — **continue** by the label (jump to the first statement of the block).

The same fragment — a named loop with an exit by label and a jump to the beginning of the block — in two
forms:

<table>
<tr><th>DSL macros</th><th>Base syntax</th></tr>
<tr><td><pre><code>outer {
    @loop {
        @break outer;     # break by label outer (like outer |>|)
        @continue outer;  # continue by label outer (like outer |<|)
    };
};</code></pre></td><td><pre><code>outer {
    [1] &lt;-&gt; {
        outer |&gt;|;   # break by label outer
        outer |&lt;|;   # continue by label outer
    };
};
</code></pre></td></tr>
</table>

The function body is a code block whose name matches the full name of the function. Therefore a
"return" transfer by the function label returns the result from it (`func_name |+ value +|`); in DSL this
corresponds to `@return`.


## Capturing outcomes (try/catch) {#catch}

Unnamed outcomes can be "caught". For capturing, code blocks with a special
semantics are used, which wrap the body in `try/catch` by the outcome class:

- `{+ ... +}` — captures positive outcomes (`OutcomePlus`);
- `{- ... -}` — captures negative outcomes (`OutcomeMinus`);
- `{* ... *}` — captures both types (`OutcomeAny`).

Implementation status (important clarifications):

- an **unnamed** `|+ value +|` *always* throws `OutcomePlus` (positive/through), and
  `|- err -|` — `OutcomeMinus` (error), regardless of the presence and depth of handlers;
- a **named** `func |+ value +|` — an ordinary `return` from the function (the label must be the current
  function or the global `::`);
- an uncaught class is propagated through; a through `|+|` passes through function calls up to
  the nearest `{+}`/`{*}`;
- capturing a value is implemented: `catch(e:OutcomeMinus)` binds the captured value as a local
  variable `e` in the branch (`CatchBlock::m_binding`, C++ `catch (trust::OutcomeMinus& e)`);
  `catch(:T)` captures by type without binding; `catch(_)` — any class not captured earlier (`OutcomeAny`).

## `try` value (try as an expression) {#try-expr}

`try` may appear on the right-hand side of an assignment — then its value is written to the target:
the success path yields the tail value of the `try` body, the outcome path yields the tail value of
the corresponding `catch` branch (or of a synthesized branch when there are no explicit `catch`
branches — the caught outcome):

```trust
r := try { f(); } catch(e:OutcomeMinus) { 0; };   # the value of f() or 0 on an outcome
```

## `finally` block {#finally}

After `try`/`catch`/`else` you can specify a `finally` block that runs on **any** exit from the
try construct — normal, `return`, `throw`, or a named transfer. The base-syntax marker is `-->`
**after** the block; the DSL form is `@finally { ... }` (expands to `--> { ... }`):

```python
@try { A } catch(e:OutcomeMinus) { B } @finally { C };
@try { A } @finally { C };
```

`finally` differs from `else` by its first token: `else` is `,[...] -->`, `finally` is `-->`.
`return`/`throw`/`break`/`continue` are forbidden inside `finally`: an RAII guard cannot perform an
outer jump, and throwing from a destructor during active unwinding leads to `std::terminate`.

## Error handling

The "negative" outcome is used to return an error only conventionally — both kinds of outcomes
are equivalent. Joint processing of a captured value in the classic try/catch style is implemented
through capture blocks (`{*}`, `{-}`, `{+}`), `try/catch` branches and the
[expression evaluation](flow/) operator: use `catch(e:Type)` to bind the captured value.

## See also

- [Context manager `with`](../operators/with/) — RAII and resource release when leaving a block.
- [Multithreading and asynchrony](../safety/concurrency/) — coroutine outcomes
  (`|^| v |^|` → `co_yield`, `|*| v |*|` → `co_await`, return in an `@[coroutine@]` function →
  `co_return`; DSL — `@co_yield`/`@co_await`/`@co_return`).
- DSL equivalents (`@return`, `@break`, `@continue`) — [Keyword syntax (DSL)](../syntax/macros/).
