---
title: Concept
tags: [syntax, language-design]
description: Concept and rules of the TrustLang programming language syntax
weight: 10
# no_list: true
---

The *TrustLang* syntax can be roughly split into several levels, each responsible for its own area:

1. **Algorithmic** — the basis that describes the algorithm itself:
   literals, [named objects](naming/), operators and control constructs
   ([Operators](../operators/)). This syntax is optimised for machine parsing and has no "syntactic sugar".
2. **Stylistic** — various techniques that do not affect the algorithm but make the code easier to read,
   for example keywords implemented with [macros](macros/).
3. **Compiler builtins** — special reserved identifiers for interacting with the compiler,
   for example for [static reflection](/en/docs/syntax/reflection/) or syntax checks.
4. **Attributes** — properties of language elements that do not change the algorithm
   but affect the details of its implementation (optimisations, C/C++ integration, etc.).
   An attribute is written in square brackets with a leading `@`, i.e. `@[ name @]`.
5. **Verification** — various [contracts](../safety/verification/) that affect neither the algorithm
   nor its implementation and are meant to prove program correctness.

## Syntax basics of *TrustLang* {#basics}

- The language is built on **grammatical rules**, not on keywords, so the lexer and parser
  stay single-pass, simple and fast.
- Terms of the source program text are processed by the macro processor,
  which replaces sequences of terms in the parser read loop.
  This allows macros to modify even basic syntactic constructs,
  while the usual keyword notation (`if`, `while`, `func`, ...) is implemented with [macros](macros/).
- All statements (operators) always end with a semicolon `;`.
- Line comments start with **`#`** or three **`///`**, and block comments, like in C++, with **`/* text */`**
  and may be nested ([more](/en/docs/syntax/comments/)).
- Almost any construct is an expression and may have a return value.
- Code blocks are written in curly braces `{ ... }`.

## Code blocks {#block}

A sequence of consecutive statements is grouped into a **code block** `{ ... }`, which
runs as a single unit and ends with a semicolon `;`. A code block returns the value
of its last statement.

Code blocks are used to limit the scope of variables (see
[Code hierarchy](../syntax/hierarchy/)) and may be named — then they act as local
transfer-of-control labels (see [Return, exceptions and error handling](../operators/errors/)).
The body of a function or class is also a code block in the namespace of its declaration.

A code block with **native syntax** `{% ... %}` contains C++ source text,
which is inserted into the output text directly (see [Native types](../types/native/)).
