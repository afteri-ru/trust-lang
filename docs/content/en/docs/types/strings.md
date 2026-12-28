---
title: Character strings
weight: 3
tags: [types]
---

*TrustLang* supports several string families that differ by their single element.

| Element | String | C++ | Literal |
|---|---|---|---|
| `:Char` | `:std::string` | `char` / `std::string` | `"…"` |
| `:Char8` | `:std::u8string` | `char8_t` / `std::u8string` | `u8"…"` |
| `:Char16` | `:std::u16string` | `char16_t` / `std::u16string` | `u"…"` |
| `:Char32` | `:std::u32string` | `char32_t` / `std::u32string` | `U"…"` |
| `:WChar` | `:std::wstring` | `wchar_t` / `std::wstring` | `L"…"` |
| `:TChar` | `:std::basic_string<TChar>` | chosen by the program | `'…'` |
| `:SysChar` (alias `:WChar`) | `:std::wstring` | system `wchar_t` / `std::wstring` | `L"…"` |

**A single literal in a character position.** A string literal containing exactly **one** element
of its family, in a use position where a character element is expected (`:Char`, `:Char8`, `:Char16`,
`:Char32`, `:WChar`, `:TChar`), is implicitly converted to that character (an analogue of `'c'` in C/C++).
In other positions the literal remains a string (`"x"` — `:std::string`, `'x'` — `:std::basic_string<TChar>`).
A multibyte narrow literal (`"ё"` — two UTF-8 bytes) is NOT a single `:Char`.
For the wide families `u"ё"`/`U"ё"`/`L"ё"` are one element.

A character is **not a number**: arithmetic over `:Char`/`:Char16`/… is forbidden; conversion to a number is explicit only
(`:Int32(ch)`, `:UInt32(ch)`), conversion of a string to a C string — via `c_str()`/`data()`. A string is not
arithmetic, but it has **built-in operators**: `+` / `+=` — concatenation (operands of one family),
`*` / `*=` — string repetition a given number of times.

## Byte strings `:std::string` {#strchar}

The single element of a byte string is `:Char` (C++ `char`, an eight-bit **signed** character,
`-128..127`). The string size is returned in bytes, and index access addresses the element
of the sequence. Since the data is interpreted as a sequence of UTF-8 characters, care is needed
when changing individual bytes.

- **The `std::string` type is C++ `std::string` (full C++ ABI).** A single template
  `std::basic_string<CharT, Traits, Alloc>` and its specializations `std::string`/`std::wstring`/…; no conversion
  to a C++ class is required. The implementation (methods, `<string>` include) comes from an explicit module load
  of `\\std();` (or `\\stdcpp\string()`); import is not transitive:
  ```trust
  \\std();                       # or \\stdcpp\string();
  s : std::string := "some/path";
  p := std::filesystem::path(s);
  ```

- **`std::string` operations.** Comparisons `==`/`!=`/`<`/`>`/`<=`/`>=`, concatenation `+`/`+=` and repetition
  `*`/`*=` are built-in operators of the family; `+` with a literal of the same family works directly.
  Cross-family conversion (e.g. `std::string` ↔ `std::u16string`) is not implicit — use an explicit family
  method (`toNarrow()`/`toWide()`/`toUtf16()`, etc.).
- **Buffer pointer: `data^()` and `data()`.** The const form `data^()` returns `const CharT*`, the non-const
  `data()` (C++17) returns `CharT*`; both are `@[dependent@]` views (while the pointer is alive the string
  cannot be changed). The `data^()`/`data()` pair is not a source mutation; a mutating call without a const
  counterpart (`push_back`, `append`) is a mutation. `std::char_traits`/`std::allocator` mirror the C++
  interface (static `char_traits` methods, `allocate`/`deallocate`).
## UTF-8/16/32 strings `:std::u8string`, `:std::u16string`, `:std::u32string` {#strchar8}

`:std::u8string` is a string of `:Char8` elements (`char8_t`, `std::u8string`), `:std::u16string` — `:Char16`
(`char16_t`, `std::u16string`), `:std::u32string` — `:Char32` (`char32_t`, `std::u32string`). Literals —
`u8"…"`, `u"…"`, `U"…"` (raw variants — with the same prefix: `u8R"…"`, `uR"…"`, `UR"…"`). These are separate
families: mixing `:std::string` and `:std::u16string` without an explicit conversion is a type error. The rule applies
in any value position, including call arguments (including native functions and methods) and collection literal
elements: a cross-family argument/element is an explicit compiler diagnostic, not a C++ error or an implicit
variant. Heterogeneity of different GROUPS (number + string) — a closed variant (T2).

## System strings `:std::wstring` {#strwchar}

The single element of a system string is `:WChar` (C++ `wchar_t`), and the size is returned in wide characters.
The size of `wchar_t` depends on the operating system: on Windows one `:std::wstring` character takes 2 bytes,
on Linux — 4. The main purpose of system strings is simplifying work in a text terminal: one character
always corresponds to one cell without converting UTF-8 code points. Literal — `L"…"` (raw —
`LR"…"`); `:SysChar` is a system alias of `:WChar` (the string is `std::wstring`).

## The chosen family `:TChar` / `:std::basic_string<TChar>` {#tchar}

`:TChar`/`:std::basic_string<TChar>` are predefined built-in types **without a built-in implementation**: the C++ projection
(`wchar_t`/`char16_t`/`char32_t` and `std::wstring`/`std::u16string`/`std::u32string`) is chosen by the **program
code** with one provider module (`\\builtin\str_tchar_wchar()`, `\\builtin\str_tchar_u16()`,
`\\builtin\str_tchar_u32()`), which is NOT auto-loaded by `\\std()`. The literal `'…'` has type `:std::basic_string<TChar>`,
and the prefix of its C++ literal is determined by the chosen `:TChar`: `wchar_t→L`, `char16_t→u`, `char32_t→U`.
Without an implementation `:TChar`/`:std::basic_string<TChar>`/`'…'` give the regular error "implementation of built-in type … is not
defined"; a second implementation — `-Wbuiltin-override`. There are no external build options: the choice is set by code only.

## Escape sequences {#escapes}

String literals support the full C++ set of escape sequences:
`\a \b \f \n \r \t \v \\ \' \" \?`, octal `\0`…`\377` (up to 3 digits), hexadecimal `\xHH…`
(greedy — consume the maximum number of hex digits), `\uHHHH`/`\UHHHHHHHH` (Unicode code point) and a line
continuation `\` + newline. An incorrect/unknown escape is a compilation error with a location. `\xNN` sets
a raw byte without UTF-8 validation; NUL (`\0`/`\x00`) is **preserved** in `:std::string` (the string stores its length):
`"\x00".size == 1`, `"x\x00y".size == 3`.

## String iteration and conversion {#iterate}

A string cursor is the single iterator template `Iterator<:Elem>` (random-access, forward direction)
marked `@[dependent@]`
(see [Collection iteration](containers/)). The `chars()` method is read-only (const): it returns a cursor over
the **elements of the family** (code units), built from the string `begin/end`; while the cursor is alive the string
must not be modified. For `:std::string` the element is a byte, for `:std::u16string` — a UTF-16 code unit (not a Unicode scalar);
iteration over Unicode characters is done after conversion (`toNarrow()`/`toUtf32()`, etc.).

```trust
s : std::string := "hello";
it : Iterator<:Char> := s.chars();
while( it ) { ch := *it; ++it; };
w : std::wstring := s.toWide();
back : std::string := w.toNarrow();
u : std::u16string := u"hello";
narrow : std::string := u.toNarrow();
```

## Non-owning view `std::string_view` {#string-view}

The non-owning string representation is the standard C++ class `std::string_view` (template `std::basic_string_view<CharT, Traits>`
and aliases `string_view`/`wstring_view`/`u16string_view`/`u32string_view`/`u8string_view`; module
`\\stdcpp\string_view()`, loaded by the umbrella `\\std()`; requires C++17). There are no TrustLang string-view wrappers.
The class is marked `@[dependent@]` and automatically gains the `static_view` capability: a literal assigned to `std::string_view`
is not copied, and a view over a `std::string` is built explicitly with `:std::string_view(s)` without copying the buffer.
The byte-oriented non-owning view is `std::span<const UInt8>` (TrustLang spelling `std::span<:UInt8^>`, element second name `:Byte`; C++20, C++ ABI `std::span<const uint8_t>`): `size/size_bytes/empty/data/[]/front/back/first/last/subspan`; helpers `byteSpanOf`/`stringFromBytes`/`spanFind`. `Byte → string` conversion is explicit (`stringFromBytes`, strict UTF-8 codec).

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
