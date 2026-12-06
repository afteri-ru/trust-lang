---
title: Character strings
weight: 3
tags: [types]
---

*TrustLang* supports several string families distinguished by their element type. Names follow one rule:
`<Element>` / `Str<Element>`. `Str<Elem>` is the single builtin template; flat `StrChar`, `StrChar8`, …
are its specializations/family names (seed instances); the C++ class template is generated from one
`string.src` implementation.

| Element | String | C++ | Literal |
|---|---|---|---|
| `:Char` | `:StrChar` | `char` / `trust::StrChar` | `"…"` |
| `:Char8` | `:StrChar8` | `char8_t` / `trust::StrChar8` | `u8"…"` |
| `:Char16` | `:StrChar16` | `char16_t` / `trust::StrChar16` | `u"…"` |
| `:Char32` | `:StrChar32` | `char32_t` / `trust::StrChar32` | `U"…"` |
| `:WChar` | `:StrWChar` | `wchar_t` / `trust::StrWChar` | `L"…"` |
| `:TChar` | `:StrTChar` | chosen by the program | `'…'` |
| `:SysChar` (alias of `:WChar`) | `:StrSysChar` (alias of `:StrWChar`) | system `wchar_t` / `trust::StrWChar` | `L"…"` |

> **The C++ string type is `trust::StrXxx`** (a `trust::Str<element,N>` specialization derived from
> `std::basic_string<element>`), not `std::string`: conversion both ways is possible, but the ABI symbols
> of exported functions taking `StrChar` do not match `std::string const&` (for an exact C++ ABI use an
> adapter `StrChar(data,size)` ↔ `std::string(data,size)`, or C-linkage with pointer+length).
> **A single literal in a character position.** A string literal containing exactly **one** element of
> its family, in a position where an element character is expected (`:Char`, `:Char8`, `:Char16`,
> `:Char32`, `:WChar`, `:TChar`), is implicitly converted to that character (the C/C++ `'c'` analogue):
> `c : Char := " ";` instead of `:Char(0x20)`, `s.push_back("x")`, `:Char("Z")`, `c == " "`. In all other
> positions the literal stays a string (`"x"` — `:StrChar`, `'x'` — `:StrTChar`). Conditions: the
> **family matches** and the element count is **exactly one**; otherwise it is an explicit compile error.
> A multibyte narrow literal (`"ё"` — two UTF-8 bytes) is NOT a single `:Char`; for wide families
> `u"ё"`/`U"ё"`/`L"ё"` is one element. Character types do not allow arithmetic.

A character is **not a number**: arithmetic on `:Char`/`:Char16`/… is forbidden; conversion to a number is
explicit only (`:Int32(ch)`, `:UInt32(ch)`); conversion to a C string goes through `c_str()`/`data()`.
A string is not arithmetic, but it has **built-in operators**: `+` / `+=` — concatenation (operands of the
same family), `*` / `*=` — repetition (string × integer, either order: `"-" * 3`, `3 * "-"`). Other
arithmetic operators (`-`, `/`, bitwise) on strings are forbidden; growing a string — `[]=`/`append`/`push_back`,
building text — a format string `"…"(args)`).

## Byte strings `:StrChar` {#StrChar}

A single element of a byte string is `:Char` (C++ `char`, an eight-bit character). The size
of the string is returned in bytes, and index access refers to the element of the sequence. Since the data
is interpreted as a sequence of UTF-8 characters, when modifying individual bytes care must be
taken.

## UTF-8/16/32 strings `:StrChar8`, `:StrChar16`, `:StrChar32` {#StrChar8}

`:StrChar8` is a string of `:Char8` elements (`char8_t`, `std::u8string`), `:StrChar16` — `:Char16`
(`char16_t`, `std::u16string`), `:StrChar32` — `:Char32` (`char32_t`, `std::u32string`). Literals are
`u8"…"`, `u"…"`, `U"…"` (raw variants use the same prefix: `u8R"…"`, `uR"…"`, `UR"…"`). These are distinct
families: mixing `:StrChar` and `:StrChar16` without an explicit conversion is a type error. The rule applies
in every value position, including call arguments (native functions and methods too) and collection literal
elements: a cross-family argument/element is an explicit compiler diagnostic, not a C++ error or an implicit
variant. Heterogeneity of different GROUPS (number + string) remains a closed variant (T2).

## System strings `:StrWChar` {#StrWChar}

A single element of a system string is `:WChar` (C++ `wchar_t`), and the size is returned in wide characters.
The size of `wchar_t` depends on the operating system: in Windows one `:StrWChar` character occupies 2 bytes,
in Linux — 4. The main purpose of system strings is to simplify work in a text terminal: one character
always corresponds to one character cell without converting UTF-8 code points. The literal is `L"…"` (raw —
`LR"…"`); `:SysChar`/`:StrSysChar` are the system aliases of `:WChar`/`:StrWChar`.

## The chosen family `:TChar` / `:StrTChar` {#TChar}

`:TChar`/`:StrTChar` are predeclared built-in types **without a built-in implementation**: the C++ projection
(`wchar_t`/`char16_t`/`char32_t` and `std::wstring`/`std::u16string`/`std::u32string`) is chosen by the
**program code** through one provider module (`\builtin\str_tchar_wchar()`, `\builtin\str_tchar_u16()`,
`\builtin\str_tchar_u32()`), which is NOT auto-loaded by `\std()`. The literal `'…'` has type `:StrTChar`,
and the prefix of its C++ literal is determined by the chosen `:TChar`: `wchar_t→L`, `char16_t→u`,
`char32_t→U`. Without an implementation `:TChar`/`:StrTChar`/`'…'` is a regular error "implementation of
built-in type … is not defined"; a second implementation is `-Wbuiltin-override`. There are no external
build options: the choice is made by the code only.

## String methods {#methods}

Strings provide the methods of the underlying C++ class: element access
(`at`, `front`, `back`), size and capacity (`size`, `length` (synonym of `size`), `empty`, `capacity`, `reserve`,
`shrink_to_fit`, `resize`), modification (`clear`, `append`, `push_back`, `pop_back`, `insert`, `erase`,
`replace`, `assign`) and operations (`find`, `rfind`, `substr`, `compare`, `starts_with`, `ends_with`,
`contains`). `find`/`rfind` return `Int64`: the position, or `-1` when the substring is not found (npos;
a deliberate deviation from the C++ `size_type`). All strings provide `c_str()` and `data()` (result — a pointer to the family element,
`ptr<const Element>`). The result of `c_str()/data()` is a dependent view (`@[dependent@]`):
while the pointer is alive the string must not be mutated/moved. Access methods (`size`, `at`, `find`, …)
are read-only and do not invalidate this view; mutating methods (`clear`, `append`, `insert`, …) do.

Access to a single element by index is the built-in operation `s[i]` (as for `:Array`): the result is typed
as the family element (`Elem`) and is **bounds-checked** (lowered to `at`). The `[]` operator is a read;
for strings `[]=` is **growing** (append), not element assignment.

## `:Char` classification {#char-class}

Locale-independent classification of a single `:Char` (a byte) — the C ctype replacement: no locale
dependence and no UB on a negative `char`. Available from `\std();`: `isAlpha(c)`/`isDigit(c)`/
`isAlnum(c)`/`isSpace(c)`, `toLower(c)`/`toUpper(c)` (return `:Char`), `codePoint(c)` (numeric code).
ASCII only: non-ASCII bytes (>= 0x80) classify as `false` / are returned unchanged.

```trust
\std();
s := "A7x";
i := isAlpha(s[0]);      # true
u := toUpper(s[2]);      # 'X'
n := codePoint(s[0]);    # 65
```

## String iteration and conversion {#iterate}

A cursor over a string is the library iterator kind `IterRandomAccess<Elem>`, marked
`@[dependent@]` (see [Iterating collections](containers/)). The `chars()` method is read-only (const): it
returns a cursor over the **family elements** (code units), built from the string's `begin/end`; while the
cursor is alive the string must not be changed. For `:StrChar` an element is a byte, for `:StrChar16` it is a
UTF-16 code unit (not a Unicode scalar); iterating Unicode characters is done after conversion
(`toNarrow()`/`toUtf32()`, etc.).

Conversion is implemented on **all** string families. Every fixed family provides
`toNarrow()` → `:StrChar` (UTF-8), `toWide()` → `:StrWChar`, `toUtf8()` → `:StrChar8`,
`toUtf16()` → `:StrChar16`, `toUtf32()` → `:StrChar32` (conversion to the same family is a copy).
The selectable `:StrTChar` provides the same methods to fixed families; the reverse conversion
**to** `:StrTChar` is not part of the generic API — it is defined by the provider module of the chosen
`:TChar`. Every implemented encoding pair goes through a single codec (UTF-8/16/32 and wide characters):
UTF-16 surrogate pairs and non-BMP code points are supported. The contract is **strict**: an invalid
sequence is a runtime error, without substituting U+FFFD; there are no implicit conversions between
families. A direct `:Str<Element>(s)` cast between families is not defined (families are distinct types):
conversion goes through `toNarrow()`/`toWide()`/`toUtf8()`/`toUtf16()`/`toUtf32()`; for an `:Any` value,
`:Str<Element>(x)` is tag-based extraction through the codec.

A dynamic value `:Any` stores a string of any family; extraction (`:Str<Element>(x)`, the `~` check,
printing) re-encodes the text with the same codec, so the strict contract applies on that path too.

```python
s : StrChar := "hello";
it : IterRandomAccess<Char> := s.chars();
@while( it ) { ch := *it; ++it; };
w : StrWChar := s.toWide();
back : StrChar := w.toNarrow();
u : StrChar16 := u"hello";
narrow : StrChar := u.toNarrow();
```

## String formatting {#format}

Any variable can be addressed as a function (by specifying parentheses after the name), thereby creating
a copy/clone of the object; for strings, such a call is used as a **data formatting template**.

Formatting is possible in two ways:

- **A `printf`-style format string** (the type `:FmtChar`/`:FmtWide`) is **not implemented** in the current version
  — the type `:FmtChar`/`:FmtWide` does not exist (see [Status](../status/)). For native functions with a `printf` string,
  the attribute `@[format("printf", pos, ...)@]` is used (parameter checking at compile time,
  example — [hello](/en/playground/?file=hello)); `%s` accepts `:StrChar`/`Char*`, `%ls` —
  `:StrWChar`/`WChar*`. `%ls` also accepts `:TChar`/`TChar*`, **only** if the program-chosen projection
  of `TChar` is `wchar_t`; for `char16_t`/`char32_t` this is an explicit family diagnostic (the projection is
  read from the target C++ facts owner, not guessed).
- **In all other cases** (any string by default), the format corresponds to the
  [{fmt}](https://fmt.dev/latest/syntax.html)/`std::format` library: the ordinal number of the argument
  (`{0}`, `{1}`) or empty `{}`. Only a `:StrChar`/`:StrWChar` **literal** may be a format string
  (a `u8"…"`/`u"…"`/`U"…"`/`'…'` literal used as a format, as well as any non-literal expression, is an explicit
  diagnostic). `@print` accepts `:StrChar` and `:StrWChar` formats (a wide string is re-encoded to UTF-8 on
  output). A **value** of any string family can be formatted: the text is re-encoded into the format context's
  encoding (UTF-8 for `:StrChar`, wide for `:StrWChar`) by the single codec, so an invalid sequence is the same
  contract error. Argument checking is performed when the string is cloned (at compile time and at runtime).
  Named arguments (`name = …`) are **not implemented**.

```python
$template := "{0}: {1}";    # format as in {fmt}
$result := $template('value', 123);
```
