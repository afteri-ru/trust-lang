---
title: Correctness proof
tags: [syntax, verification]
description: >
    Trust contracts (pre/postconditions and assertions) and their checking by an SMT solver (AoRTE)
weight: 80
draft: true
---

TrustLang provides **static checking of dynamic expressions** — formal analysis of
AoRTE ("Absence of Run-Time Errors") following the gnatprove approach in Ada: the compiler checks the
correctness of **user** assertions at compile time rather than proving the
program correct as a whole.

The analysis gives no false positives, although false negatives are possible: if there is no
error at compile time — there are no problems in the checked places; a report of a possible error does not always
correspond to reality (the tool can be wrong).

## Trust constructs (pre/postconditions and assertions) {#trust}

Preconditions, postconditions and assertions are given by three DSL macro mnemonics (or their
"raw" marker equivalents):

- precondition `trust_pre( <logical expression> )` ↔ `@{ pre --> <expression> @}`;
- postcondition `trust_post( <logical expression> )` ↔ `@{ post --> <expression> @}`;
- assertion `trust_assert( <logical expression> )` ↔ `@{ check --> <expression> @}`;
- invariant `trust_invariant( <logical expression> )` ↔ `@{ invariant --> <expression> @}`.

Placement rules:

- pre- and postconditions are given after the function name in its definition;
- an assertion — after a variable/type name or as a standalone statement `@{ <kind> --> ... @};` in the body;
- in a precondition parameter names are available, but using the function's own name is an error;
- in a postcondition the function name denotes the return value and is available along with the parameters;
- the type on which an assertion is set cannot be inferred automatically (`x := ...`) — an
  explicit annotation is needed (`x :T := ...`).

## How it is checked {#how}

The compiler checks trust constructs in two ways:

- **runtime checks** — conditions are embedded into the code as checks (a single mechanism of
  `@assert`/trust conditions);
- **SMT verification (Z3)** — a task is generated from the conditions (SMT-LIB 2, `.smt2`) and either
  dumped for an external solver or executed automatically with a counterexample message
  on violation.

The behaviour is set by the options `-Wsolver` and `--solver-mode`; the values and auxiliary flags
need not be listed here — they are available in the reference `trustc --help` / `trustc -Whelp`.

### How to read the result (in simple words) {#reading-result}

The solver answers with the service words `sat`/`unsat`; for a human they mean:

| Answer | What it means |
|---|---|
| `unsat` | **no violations found** — the requirements hold for all admissible inputs |
| `sat` | **a violation found** — input values are shown below (an example violation) |
| `unknown` | **could not check** — the solver gave no answer |
| check not performed | the code is outside the checked area (see below) or the solver is unavailable |

`sat`/`unsat` are SMT-LIB 2 (Z3) protocol words: they stay in `.smt2` and are shown in parentheses next to the ordinary wording,
so that no theory knowledge is required.

Each violation message is tied to the source (`file:line`) and states the **obligation kind**:
postcondition, assertion, loop invariant (entry/preservation), call precondition
or type assertion.

## Checked area {#scope}

Not every code can be checked. Native calls without a model, ownership references (`shared`/`weak`/
`unique`), `:Any`, generic parameters, strings/tensors and loops without an invariant **do not participate**
in the proof; also out of scope: `match`/`with`/`try`, exceptions (`throw`), swap/reset
(`a :=: b`, `x :=: _`), `append`, destructuring and writing to a field/element (`a[i] := x`,
`p.f := x`). If such code occurs, the compiler issues the diagnostic
`-Wverify-envelope` (by default `warning`) and does **not** consider the condition checked: such a
check is skipped and counted separately. The proof profile is
`--solver-mode=calculate -Wverify-envelope=error` (any unverifiable construct makes
the check fail). The full list — `include/solver/VERIFICATION_ENVELOPE.md`.

## Examples {#examples}

### Function contracts {#contracts}

Precondition `trust_pre`, postcondition `trust_post`:

```trust
func(x:Int32):Int32
    trust_pre( x > 0 )          # precondition
    trust_post( func > x )      # postcondition; func — the return value
:= { x + 1 };
```

### Loops and invariants {#loops}

A loop is verified by induction over an explicit invariant before the loop:

```trust
@{ invariant --> i >= 0 @};        # invariant before the loop
while ( i < n ) { ... };
```

Bounded loop unrolling (per loop) — with the term `z3_unroll(N)` inside the invariant
contract:

```trust
@{ invariant --> z3_unroll(3) @};  # unroll the loop for 3 iterations
while ( cond ) { ... };
```

### Quantifiers and auxiliary values {#quantifiers}

`z3_forall(i, P)` / `z3_exists(i, P)` — quantifiers over the bound variable `i` (declared
earlier); `z3_old(x)` — the initial value, `z3_result` — the result:

```trust
trust_post( z3_forall(i, 0 <= i and i < count) => arr[i] > 0 )
```

## Limitations and status {#limits}

Implemented: function contracts (pre/postconditions, assertions; integers → BitVec; body — symbolic execution over MIR (CFG)),
branches (`if`/`else` → `ite`), loops with invariant induction or unrolling `z3_unroll(N)`,
interprocedural calls (a contract axiom), arrays (`select`/`store`), standalone/variable and
type assertions, bitwise operators. Uncovered constructs do not participate in the proof.
