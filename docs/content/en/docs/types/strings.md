---
title: Character strings
weight: 3
tags: [types]
---

*TrustLang* supports several string families that differ by their single element.

| Element | String | C++ | Literal |
|---|---|---|---|
| `:Char` | `:StrChar` | `char` / `trust::StrChar` | `"…"` |
| `:Char8` | `:StrChar8` | `char8_t` / `trust::StrChar8` | `u8"…"` |
| `:Char16` | `:StrChar16` | `char16_t` / `trust::StrChar16` | `u"…"` |
| `:Char32` | `:StrChar32` | `char32_t` / `trust::StrChar32` | `U"…"` |
| `:WChar` | `:StrWChar` | `wchar_t` / `trust::StrWChar` | `L"…"` |
| `:TChar` | `:StrTChar` | chosen by the program | `'…'` |
| `:SysChar` (alias `:WChar`) | `:StrSysChar` (alias `:StrWChar`) | system `wchar_t` / `trust::StrWChar` | `L"…"` |

**A single literal in a character position.** A string literal containing exactly **one** element
of its family, in a use position where a character element is expected (`:Char`, `:Char8`, `:Char16`,
`:Char32`, `:WChar`, `:TChar`), is implicitly converted to that character (an analogue of `'c'` in C/C++).
In other positions the literal remains a string (`"x"` — `:StrChar`, `'x'` — `:StrTChar`).
A multibyte narrow literal (`"ё"` — two UTF-8 bytes) is NOT a single `:Char`.
For the wide families `u"ё"`/`U"ё"`/`L"ё"` are one element.

A character is **not a number**: arithmetic over `:Char`/`:Char16`/… is forbidden; conversion to a number is explicit only
(`:Int32(ch)`, `:UInt32(ch)`), conversion of a string to a C string — via `c_str()`/`data()`. A string is not
arithmetic, but it has **built-in operators**: `+` / `+=` — concatenation (operands of one family),
`*` / `*=` — string repetition a given number of times.

## Byte strings `:StrChar` {#strchar}

The single element of a byte string is `:Char` (C++ `char`, an eight-bit **signed** character,
`-128..127`). The string size is returned in bytes, and index access addresses the element
of the sequence. Since the data is interpreted as a sequence of UTF-8 characters, care is needed
when changing individual bytes.

- **Conversion to native `std::string`/`std::filesystem::path`.** Type import is not transitive:
  ```trust
  \\stdcpp\filesystem(); \\stdcpp\string();
  s : StrChar := "some/path";
  ss : std::string := :std::string(s);
  p := std::filesystem::path(ss);
  ```

- **Comparisons and appending with a literal on `std::string`.** For the imported `std::string`
  (`\\stdcpp\string();`) the operations `==`/`!=`/`<`/`>`/`<=`/`>=` and `+=` with a string literal/`StrChar`
  are supported by explicit overloads (`s == ""`, `s != ""`, `s += "x"`); concatenation `+` — with `std::string`
  (`s + :std::string("x")`) or with the method `s.append("x")`; there is no global implicit conversion between string families —
  conversion `StrChar` ↔ `std::string` is still explicit (`:std::string(s)`).

## UTF-8/16/32 strings `:StrChar8`, `:StrChar16`, `:StrChar32` {#strchar8}

`:StrChar8` is a string of `:Char8` elements (`char8_t`, `std::u8string`), `:StrChar16` — `:Char16`
(`char16_t`, `std::u16string`), `:StrChar32` — `:Char32` (`char32_t`, `std::u32string`). Literals —
`u8"…"`, `u"…"`, `U"…"` (raw variants — with the same prefix: `u8R"…"`, `uR"…"`, `UR"…"`). These are separate
families: mixing `:StrChar` and `:StrChar16` without an explicit conversion is a type error. The rule applies
in any value position, including call arguments (including native functions and methods) and collection literal
elements: a cross-family argument/element is an explicit compiler diagnostic, not a C++ error or an implicit
variant. Heterogeneity of different GROUPS (number + string) — a closed variant (T2).

## System strings `:StrWChar` {#strwchar}

The single element of a system string is `:WChar` (C++ `wchar_t`), and the size is returned in wide characters.
The size of `wchar_t` depends on the operating system: on Windows one `:StrWChar` character takes 2 bytes,
on Linux — 4. The main purpose of system strings is simplifying work in a text terminal: one character
always corresponds to one cell without converting UTF-8 code points. Literal — `L"…"` (raw —
`LR"…"`); `:SysChar`/`:StrSysChar` are system aliases of `:WChar`/`:StrWChar`.

## The chosen family `:TChar` / `:StrTChar` {#tchar}

`:TChar`/`:StrTChar` are predefined built-in types **without a built-in implementation**: the C++ projection
(`wchar_t`/`char16_t`/`char32_t` and `std::wstring`/`std::u16string`/`std::u32string`) is chosen by the **program
code** with one provider module (`\builtin\str_tchar_wchar()`, `\builtin\str_tchar_u16()`,
`\builtin\str_tchar_u32()`), which is NOT auto-loaded by `\std()`. The literal `'…'` has type `:StrTChar`,
and the prefix of its C++ literal is determined by the chosen `:TChar`: `wchar_t→L`, `char16_t→u`, `char32_t→U`.
Without an implementation `:TChar`/`:StrTChar`/`'…'` give the regular error "implementation of built-in type … is not
defined"; a second implementation — `-Wbuiltin-override`. There are no external build options: the choice is set by code only.

## Escape sequences {#escapes}

String literals support the full C++ set of escape sequences:
`\a \b \f \n \r \t \v \\ \' \" \?`, octal `\0`…`\377` (up to 3 digits), hexadecimal `\xHH…`
(greedy — consume the maximum number of hex digits), `\uHHHH`/`\UHHHHHHHH` (Unicode code point) and a line
continuation `\` + newline. An incorrect/unknown escape is a compilation error with a location. `\xNN` sets
a raw byte without UTF-8 validation; NUL (`\0`/`\x00`) is **preserved** in `:StrChar` (the string stores its length):
`"\x00".size == 1`, `"x\x00y".size == 3`.

## String iteration and conversion {#iterate}

A string cursor is the standard library view iterator `IterRandomAccess<Elem>` marked `@[dependent@]`
(see [Collection iteration](containers/)). The `chars()` method is read-only (const): it returns a cursor over
the **elements of the family** (code units), built from the string `begin/end`; while the cursor is alive the string
must not be modified. For `:StrChar` the element is a byte, for `:StrChar16` — a UTF-16 code unit (not a Unicode scalar);
iteration over Unicode characters is done after conversion (`toNarrow()`/`toUtf32()`, etc.).

```trust
s : StrChar := "hello";
it : IterRandomAccess<Char> := s.chars();
while( it ) { ch := *it; ++it; };
w : StrWChar := s.toWide();
back : StrChar := w.toNarrow();
u : StrChar16 := u"hello";
narrow : StrChar := u.toNarrow();
```

## String formatting {#format}

Strings can be used as a **data format template**.
Formatting is possible in two ways:

- **`printf` style.** The style is set by the **explicit** attribute `@[format("printf", [string_index], [first_to_check])@]`
on the declaration of a function that takes a format string and an arbitrary number of arguments to format in `printf` style.
- **`std::format`/`{fmt}` style.** Automatic conversion of a type into its string representation.
Besides ordinal argument numbers (`{0}`, `{1}`), named placeholders `{$name}` can be used.
Named arguments `name = value` (or `.name = value`) are recalculated into explicit positional indices preserving the argument order and evaluation.

```trust
$template := "{0}: {1}";    # format as in {fmt}
$result := $template('value', 123);
$named := "ab{$name}{}"(7, name = "N");   # → "abN7" (positional indices {1}{0})
```
