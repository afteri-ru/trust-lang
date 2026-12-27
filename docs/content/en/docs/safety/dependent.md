---
title: Pointer invalidation
tags: [safety, references, dependent]
description: Prohibiting mutation of the source while derived views are alive
weight: 70
---

C++ has a fundamental problem of reference and iterator invalidation in memory —
a situation where a reference, pointer or iterator stops pointing to a valid object and using it leads to undefined behaviour.

TrustLang tracks such references or objects that hold such references
themselves, by marking them with the `@[dependent@]` attribute, and reports modification of the source at compile time.
The diagnostic is issued at the point where the reference source is modified.

> This is not the Rust borrow model! What is checked is exactly the **invalidation of a view when the source is mutated
> or moved**, not exclusivity or transfer of borrows/ownership.

The `@[dependent@]` attribute is a **property** (a dependency), not a separate reference kind. It is copied
on creation and assignment (`x := w`, `y = w`). Without the attribute `& v` is an ordinary reference.

## Example {#example}

```trust
s : StrChar := "abcdef";
xs : Vector<StrSpan> := [strSpanOf(s),];
s = "changed";        # compiler error: the source is changed while xs is alive
```

## Invalidation control (releasing a view) {#release}

The dependency is cleared in any of the following ways:

- rebinding the variable with the reference to another value (`w = b;`);
- resetting (clearing) the reference (`w = _;`);
- the reference leaving the scope;
- calling a method of the object marked `@[releases@]` (for example `clear()`/`reset()`).

```trust
s : StrChar := "abc";
p := s.c_str();     # @[dependent@]-view
p = _;              # released the view
s = "xyz";          # mutation of the source is allowed
```

## What is not a violation {#not-violation}

- A copy of a value (`obj[i]`, copying an object) is not a view.
- Const methods of the source (that do not mutate data) do not invalidate the view.

More in [Memory management](memory/). [Example in the playground](/en/playground/?file=refs).
