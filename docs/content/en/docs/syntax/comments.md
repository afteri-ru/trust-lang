---
title: Comments and documentation
tags: [syntax, comments, documentation]
description: TrustLang comments and documentation comments of declarations (leading and trailing)
weight: 25
---

In **TrustLang** comments are split into ordinary ones (they never reach the AST or the generated
C++) and **documentation** comments — they are attached to a declaration or statement and are
available to tooling (LSP hover) and to the reader of the generated C++ code.

## Ordinary comments {#ordinary}

Ordinary comments are **`# text`** (a comment up to the end of the line) and **`/* text */`**
(an ordinary block comment, may be nested).
Ordinary comments may appear anywhere in the source text.

## Documentation comments {#documentation}

Documentation comments are attached to a declaration/statement:

| Form | Kind | Documents the declaration |
|---|---|---|
| `## text` | leading line | that **follows** |
| `/// text` | leading line | that **follows** |
| `/** text */` | leading block | that **follows** |
| `##< text` | trailing line | that **precedes** |
| `///< text` | trailing line | that **precedes** |
| `/**< ... */` | trailing block | that **precedes** |

The block documentation comment `/** */` is **not nestable**, unlike the ordinary block
comment `/* */`, which does allow nesting. There is no trailing block form `/**<` without the closing `*/`.

### Comment examples {#examples}

```trust
## Documentation of the variable before its declaration
x := 42;
```

```trust
x := 1; ##< Trailing documentation comment for the variable x
```

A trailing comment documents the **previous** declaration/statement. In the generated C++ it is
printed **after** that declaration on its line — the position is preserved:

```cpp
int8_t x = 1; ///< Trailing documentation comment for the variable x
```

### Suppressing comments in C++ {#suppression}

By default documentation comments are emitted into the generated C++ file.
Comment output is controlled by the option `-fcomments` or `-fno-comments`
to suppress comment output.
