---
title: Module structure
linkTitle: Module structure
tags: [modules, packages, libraries]
description: TrustLang files, modules, libraries and packages
weight: 72
---

TrustLang code is built from familiar levels: sources, libraries and applications.

| Item | Purpose |
|---|---|
| `*.src` | source text (a module is an import unit) |
| `*.trust` | source package: `*.src` files and/or nested packages |
| `*.hppt` | generated C++ module header (interface for C++) |
| `*.cppt` | generated C++ implementation (do not edit) |
| `*.a` / `*.so` | library with the regular C++ ABI |
| application | final executable |

## Modules and visibility

- A module is imported by path (`\\path;`; groups and packages — see [Code hierarchy](syntax/hierarchy/)).
- Declarations in a file are private by default; only what is declared in the file interface
  (`\path { ... };`) or marked for export is visible outside.
- A module is not part of the C++ name: the ABI is defined by programmer namespaces (`ns::name`), so
  a TrustLang module can replace a C++ translation unit without changing caller code.
- The interface (`*.hppt`) is self-contained: a client includes it without depending on internal
  module files.

## Packages

A `*.trust` package is a portable source archive with a manifest and description. Dependencies,
caching and fetching are handled by the separate [trust-pm](pm/) manager; the compiler only checks
that required packages are available on the search paths.

See [Code hierarchy](syntax/hierarchy/) for file, group and import syntax.
