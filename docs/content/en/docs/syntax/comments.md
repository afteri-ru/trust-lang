---
title: Comments and documentation
tags: [syntax, comments, documentation]
description: TrustLang comments and documentation comments of declarations (leading and trailing)
weight: 25
---

In **TrustLang** comments are split into ordinary ones (they never reach the AST or the generated
C++) and **documentation** comments, which are attached to a declaration or statement and are
available to tooling (LSP hover) and to the reader of the generated C++ code.

## Ordinary comments

| Form | Meaning |
|---|---|
| `# text` | comment up to the end of the line (not carried to C++) |
| `/* text */` | block comment (nestable) |

Ordinary comments are removed by the lexer and never appear in the AST.

## Documentation comments

| Form | Kind | Attached to |
|---|---|---|
| `## text` | leading line | the declaration/statement that **follows** |
| `/// text` | leading line | the declaration/statement that **follows** |
| `/** text */` | leading block | the declaration/statement that **follows** |
| `##< text` | trailing line | the declaration/statement that **precedes** |
| `///< text` | trailing line | the declaration/statement that **precedes** |
| `/**< ... */` | trailing block | the declaration/statement that **precedes** |

The block trailing form `/**< ... */` may appear **several times on the same line** (unlike the
line `##<`/`///<` forms, which consume the rest of the line) and may be multiline; each block starts its own
trailing doc. The block documentation comment `/** */` is **not nestable**; the ordinary block
comment `/* */` is nestable. There is no trailing block form `/**<` without the closing `*/`.

In generated C++ the `##`/`##<` forms are **normalized** to `///`/`///<` because `#` starts a
preprocessor directive in C++. Source `///`/`///<` already match that form and are generated unchanged.
A `//` (two slashes) sequence in TrustLang is integer division, not a comment: the C++ habit
`// text` yields a targeted diagnostic with a fix-it replacing it with `#` (no cascaded errors on
the next line).

### Leading comment

A comment placed before a declaration documents that declaration:

```trust
## Variable documentation
x := 42;
```

Consecutive `##` lines form a multi-line block and preserve the source order.

### Trailing comment

Written **after** the declaration/statement and **on the same line**:

```trust
x := 1; ##< documentation of the variable x
```

A trailing comment documents the **previous** declaration/statement. In generated C++ it is printed
**after** that declaration on the same line, so the position is preserved:

```cpp
int8_t x = 1; ///< documentation of the variable x
```

If `##<` starts on a separate line, the visual attachment disagrees with the marker (the marker means
"previous"), so the compiler reports the `trailing-doc-line` warning: use a leading `##` comment
before the next declaration, or move `##<` onto the line of the documented declaration.

### Where it is allowed

- variables, functions, types (`::=`, record/class definitions), **fields and methods of a
  record/class**;
- top-level statements and statements inside blocks (function bodies, `if`/`while`, `match`, etc.).

```trust
Box ::= :Class {
  ## line one
  ## line two
  get(): Int32 := { return 0; };
};
```

For a non-declaration statement (a function call, for example) a trailing comment stays a separate
comment **after** the statement (there is no declaration to document).

### Generated C++ and suppression

- Leading comments are printed before the declaration, trailing ones after it (on the declaration
  line).
- `-fcomments` (default) generates documentation comments, `-fno-comments` suppresses all of them
  (leading and trailing).
- Documentation is stored in the AST (`documentation` of the declaration) and is used by the LSP for
  hover.

## See also

- [Naming](naming/) — naming conventions.
- [Macros and DSL](macros/) — documenting macros with the `##`/`##<` forms.