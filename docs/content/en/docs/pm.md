---
title: Package manager
linkTitle: Package manager
tags: [packages, cli, json]
description: The trust-pm application — packages, dependencies, cache and offline mode
weight: 73
draft: true
---

The `trust-pm` package manager is a separate application that manages dependencies and
packages. The compiler talks to it through the command line and machine-readable JSON output;
network access and dependency management are not built into the compiler.

## Commands {#commands}

| Command | Purpose |
|---|---|
| `trust-pm --version` | application and protocol version |
| `trust-pm capabilities --json` | list of capabilities |
| `trust-pm info <path>` | package and manifest information |
| `trust-pm pack <dir> -o <out.trust>` | deterministic packing of a directory into `*.trust` |
| `trust-pm resolve --manifest <file>` | resolution of the dependency graph |
| `trust-pm fetch` / `install` | download and install into the cache |
| `trust-pm list --cache <dir>` | cache contents |

All commands support `--json`: the response looks like
`{ "protocol": 1, "ok": true, "data": { ... }, "errors": [] }`.
Modes: `--offline` (cache only), `--frozen` (only `trust.lock.json`).

## The `*.trust` package {#package}

A package is a portable `tar` + `zstd` archive with `*.src` sources and nested packages, the
`trust.pkg.json` manifest and a `README.md` description. Re-packing the same tree produces the same archive and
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

Version — `MAJOR.MINOR.PATCH`; ranges: `*`, `=`, `>=`, `>`, `<=`, `<`, `^`, `~` and their conjunction
through a comma (`^1.2,<1.5`).

## Cache and compiler integration {#cache}

The cache stores artifacts by sha256 and is protected by a lock; `trust.lock.json` pins the resolved
set and hashes, so `--frozen --offline` builds the project without network access.

If `trust.pkg.json` lies next to the source, the compiler invokes `trust-pm resolve` (the mode
is controlled by `--pm-mode=auto|on|off`; path — `--pm=<path>`, source — `--pm-source=<dir|url>`,
cache — `--pm-cache=<dir>`). Registry format, signing and system packages `.deb`/`.rpm` are separate
tasks.
