---
title: How the compiler works
tags: [architecture, compiler]
linkTitle: How the compiler works
description: A brief overview of TrustLang compilation
weight: 70
---

TrustLang is a compiled language: it is transpiled to C++ and built by an external C++ compiler.
There is no interpreter: the result is a regular binary and readable C++ code linked to the source
by a line map. Compiler errors point to the `.src` source.

## Stages

1. Reading the source: lexer, macro processor and parser build a parse tree.
2. Semantic analysis: names and scopes, types and type inference, overloads, contracts and safety
   checks. If errors are found, code generation does not run.
3. Representation preparation: effect and control-flow analysis, choice of value representation.
4. C++ generation: module headers and translation units, native calls and embedded C++.
5. Build and linking by an external C++ compiler; C++ errors and warnings are mapped back to
   source lines.

## Backends and checks

- **C++ backend (default)** — full access to the C/C++ ecosystem: native types, templates, embedded
  C++ and exact ABI export.
- **LLVM backend** — experimental code generation without C++ for a scalar subset of the language
  (without embedded C++ blocks).
- **SMT backend** — contract checking and proof obligations.

The compiler performs language-level optimization (choosing a concrete type or a closed variant
instead of an erased representation) and delegates the machine level (registers, inlining,
vectorization) to the target compiler. Safety checks remain observable in optimized builds.
