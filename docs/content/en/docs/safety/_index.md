---
title: Guarantees and safety
tags: [trust-lang, safety, verification, memory]
weight: 50
description: Overview of TrustLang features responsible for code safety and quality
---

This section collects *TrustLang* capabilities responsible for **safety and quality** of
programs: safe memory management, data-race protection, compile-time correctness checks
and formal verification.

> **Safety is a mandatory requirement, not an option.** The C++ principle "you don't pay for what
> you don't use" **does not apply** to safety/reliability: guarantees and checks must not be
> disabled for convenience or performance. Relaxing requirements is allowed **only with proven
> safety** of the code (an SMT proof, a checked contract/invariant); otherwise the full set of
> guarantees applies, and the checks remain as observable operations and are not removed by optimizations.

Each capability is described in detail **in exactly one place** (the source page) and is only
mentioned here with a summary and a link. Complete option/diagnostic lists are not duplicated —
their source is the tool reference (`trustc --help`, `trustc -Whelp`, LSP hovers).

## Section capabilities {#features}

| Capability | Summary | In detail (source) |
|---|---|---|
| Safe memory management without GC | RAII, strong/weak references, prohibition of strong cyclic references, stack protection | [Memory](memory/) |
| Race protection and access synchronisation | Automatic inter-thread synchronisation when accessing shared data | [Memory](memory/) |
| Contract programming | Pre/postconditions and assertions (`trust_pre`/`trust_post`/`trust_assert`) | [Verification](verification/) |
| Formal verification (SMT) | Automatic Z3 run over contracts, loop invariants, quantifiers | [Verification](verification/) |
| Static typing and cast control | Nominal type checking at compile time; range-checked narrowing | [Type system](../types/concept/) |
| Range checks of numbers | An error on leaving the type range, not silent overflow | [Numbers](../types/numbers/) |
| Integer overflow control | Built in and **enabled by default**: signed arithmetic overflow (UB in C++) → a catchable `Error` | [Numbers](../types/numbers/#overflow) |
| Stack overflow protection (stack check) | Stack overflow → a catchable `stack_overflow` exception instead of a segfault | [stack_check](stack_check/) |
| Invalidation control of derived views (`@[dependent@]`, `-Wdependent-*`) | Prohibiting mutation/move of a source while views are alive (dangling references); not the Rust borrow model | [dependent](dependent/) |

> The safe memory model has been ported to C++ in a separate project
> [memsafe](https://github.com/rsashka/memsafe).

## Related topics {#related}

- **Multithreading and asynchrony** (coroutines, `:AsyncTask`/`:AsyncPool`) are
  a functional language capability, not a safety feature; they are described in
  [Multithreading and asynchrony](concurrency/). Safety only covers
  race protection, which the reference model from [Memory](memory/) provides.
