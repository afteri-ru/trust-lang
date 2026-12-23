---
title: Package manager
linkTitle: Package manager
tags: [packages, cli, json]
description: The trust-pm application — packages, dependencies, cache and offline mode
weight: 73
---

The `trust-pm` package manager is a separate application that handles dependencies and packages.
The compiler talks to it through the command line and machine-readable JSON output; network and
dependency management are not built into the compiler.

## Commands

| Command | Purpose |
|---|---|
| `trust-pm --version` | application and protocol version |
| `trust-pm capabilities --json` | capability list |
| `trust-pm info <path>` | package and manifest details |
| `trust-pm pack <dir> -o <out.trust>` | deterministic packing into `*.trust` |
| `trust-pm resolve --manifest <file>` | dependency graph resolution |
| `trust-pm fetch` / `install` | fetch and install into the cache |
| `trust-pm list --cache <dir>` | list cached artifacts |

Every command supports `--json`: the reply is
`{ "protocol": 1, "ok": true, "data": { ... }, "errors": [] }`.
Modes: `--offline` (cache only), `--frozen` (only `trust.lock.json`).

## The `*.trust` package

A package is a portable `tar` + `zstd` archive with `*.src` sources and nested packages, a
`trust.pkg.json` manifest and a `README.md`. Re-packing the same tree yields the same archive and
the same hash; integrity is verified by an external index/lock file.

Minimal manifest:

```json
{
  "schema": 1,
  "name": "acme/foo",
  "version": "1.2.0",
  "dependencies": { "acme/bar": "^2.0" }
}
```

Version is `MAJOR.MINOR.PATCH`; ranges: `*`, `=`, `>=`, `>`, `<=`, `<`, `^`, `~` and their conjunction
separated by commas (`^1.2,<1.5`).

## Cache and compiler integration

Artifacts are cached by sha256 and protected by a file lock; `trust.lock.json` pins the resolved
set and hashes, so `--frozen --offline` builds without network access.

When `trust.pkg.json` sits next to the source, the compiler calls `trust-pm resolve` (controlled by
`--pm-mode=auto|on|off`; path `--pm=<path>`, source `--pm-source=<dir|url>`, cache
`--pm-cache=<dir>`). Registry format, signing and `.deb`/`.rpm` packages are separate tasks.
