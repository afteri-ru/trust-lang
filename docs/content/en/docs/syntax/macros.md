---
title: Macros and DSL
tags: [syntax, macros]
weight: 30
---

Macros in **TrustLang** are a **syntactic extension** (DSL) mechanism, not a type-level
metaprogramming one. Macros are expanded before the AST and the type system are built, so they do
not see data types, are not checked by the type system and cannot choose an implementation by type.

A macro is one or more consecutive terms that are replaced by another term or by a whole
syntactic construct (a sequence of lexemes) and act as specialised regular expressions for
searching and replacing sequences of terms.

### Defining macros {#definition}

A macro definition consists of three parts:
**`@@` <macro name> <body marker> <macro body> `@@@@` ;**, where the body marker is `@@`
(a sequence of terms) or `@@@` (a text string), and `@@@@` is the universal terminator.

A macro name may contain one or more lexemes (terms), where the first name must be symbolic.

The macro body may be a valid language expression, a sequence of lexemes (enclosed in double
"at" signs **"@@"**, i.e. **`@@ lexeme1 lexeme2 @@`**) or a plain text string (which must be given between
triple "at" signs **"@@@"**, i.e. **`@@@ text string @@@@`**).

Macros have **file scope**. Macros defined in an imported file are local to it and after the
import completes are **not visible** to the importer. Macros of the calling file defined **before** the import statement
are visible in the imported file (it inherits the macro scopes already open).
Therefore shadowing of local and global variables during [name resolution](/en/docs/syntax/naming/)
is possible only within the visible macro scope.

After the first term a macro name may contain one or more patterns (matching templates).
A *pattern* is a term that, when matching a sequence of lexemes against a macro identifier,
can be replaced by any other single term (i.e. it is in fact matching against the given pattern).

### Macro arguments and their expansion {#args}

Macros can be defined both with arguments (parameters in parentheses) and without them.
If a macro was defined with arguments, they are checked by the macro processor when the macro is defined and expanded.
If a macro was defined without arguments, *their presence is ignored by the macro processor*.

The **first term of a macro name is the key of a macro *group***: one group may contain **many
macros with the same first name but a different arity** (a different number/set of extra
terms), for example `break`, `break $label`, `break $a $b`.

On expansion the **longest (most specific)** macro of the group is chosen — the one that consumes
the most terms of the input buffer.

Macros with parenthesised arguments and without them are different signatures too: the call form and the
parenthesis-less form with one first name can coexist (the parenthesis-less form also matches a call,
consuming only the first term; the call form matches the whole call).

```trust
    @@ macro @@ term @@@@; # Macro without arguments
    @@ macro $value @@ term(@$value) @@@@; # Macro with an extra pattern term (different arity)

    @macro;        # OK -> term();        (arity 1 form)
    @macro 42;     # OK -> term(42);      (arity 2 form, longest-match)
```

If arguments were given in the macro definition, the place for inserting them into the macro body
is written as a local variable name preceded by the **"@"** character, i.e. **@$arg**.

The place for inserting the number of arguments actually passed is marked by the lexeme **"@$#"**.
If the passed arguments are to be inserted as a dictionary, the insertion place is marked by the lexeme **"@$\*"**.

If a macro accepts an arbitrary number of arguments (the macro arguments are terminated by an ellipsis),
their insertion place in the macro body is marked by the lexeme **"@$..."**.

By analogy with the C/C++ preprocessor, the **"@##"** operator is used to paste two lexemes into one in the macro body,
and the **@#**, **@#"** or **@#'** operators convert a lexeme into a text string, for example,
`@@ macro($arg) @@ func_ @## @$arg( @#" arg ) @@@@;`, then the call `macro(name);` is transformed into `func_name ("name");`

Macro usage examples:

```trust
    # Macros with a sequence-of-terms body
    @@ macro @@        replace @@@@;
    @@ macro2(arg) @@  { call(@$arg); call()} @@@@;

    # The macro body may be an incomplete expression
    @@ if(...) @@    [ @$... ]--> @@@@;
    @@ elif(...) @@  ,[ @$... ]--> @@@@;
    @@ else @@       ,[...]--> @@@@;

    # The conditional statement written using
    # the macros defined above
    if( condition ){
        ...
    } elif( condition2 ) {
        ...
    } else {
        ...
    };
```

For example, the same "loop up to 5" logic in two forms:

<table>
<tr><th>DSL macros</th><th>Base syntax</th></tr>
<tr><td><pre><code>count := 1;
while( true ) {
    if( count &gt; 5 ) {
        return 42;
    };
    count += 1;
};</code></pre></td><td><pre><code>count := 1;
[ 1 ] &lt;-&gt; {
    [ count &gt; 5 ] --&gt; {
        %| 42 |%;
    };
    count += 1;
};
</code></pre></td></tr>
</table>

### Keywords {#keywords}

Keywords are macros from the `keywords` list in the file `stdlib/core/dsl.src`,
which can be printed as a reference with `trustc -Whelp-keywords`.

## Platform macros and conditional compilation {#platform}

For different target systems the compiler provides predefined macros
to control conditional compilation:

- `@_TARGET_TRIPLE_` — the triple of the target system;
- `@_TARGET_OS_` — the operating system `windows | linux | darwin`;
- `@_TARGET_ARCH_` — the architecture (the first component of the triple).

Choosing one of N branches is the pragma `@_OPTION_SWITCH_(@_TARGET_OS_, <label>, <branch>, ..., _, <default>)`.
Branches are given as "raw sequences of characters" in double back quotes (`` ``...`` ``); the label `_` is
the default branch, and unchosen branches do not get into the program.

Boolean features are checked with `@_OPTION_TRUE_`/`@_OPTION_FALSE_`/`@_OPTION_IIF_`. Low-level platform code
(`dlopen`/`LoadLibraryW`, encodings, allocators) stays in native C++ behind a stable header.

For conditional compilation you can check feature flags that are switched on/off by `-f<flag>`/`-fno-<flag>` or
`-W<flag>`/`-Wno-<flag>`.

```trust
platformName(): std::string :=
    @_OPTION_SWITCH_(@_TARGET_OS_,
        "windows", ``{ return "win"; }``,
        "linux",   ``{ return "lin"; }``,
        _,         ``{ return "other"; }``);

# Selection by the FEATURE flag `assert`, switched on by `-Wassert`.
buildKind(): std::string :=
    @_OPTION_IIF_("assert", ``{ return "checked"; }``, ``{ return "fast"; }``);
```
