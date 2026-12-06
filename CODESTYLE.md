# TrustLang Coding Style

## 0. Версионирование

Проект использует семантическое версионирование MAJOR.MINOR.PATCH. Во время начального этапа разработки (MAJOR = 0) нумерация сдвинута на один разряд вправо. Релизные версии всегда начинаются с первого номера (x.1.x или 0.x.1 на начальном этапе разработки).


## 1. Naming

| Entity | Pattern | Example |
|---|---|---|
| Macro | `ALL_CAPS` | `ASSERT_NOT_NULL` |
| Class, struct, type alias | PascalCase | `TokenStream` |
| Function, method | camelCase | `parseToken` |
| Local variable | snake_case | `token_count` |
| Member field | `m_snake_case` | `m_token_list` |
| Static member | `s_snake_case` | `s_instance` |
| Global variable | `g_snake_case` | `g_verbosity` |
| `enum` or `enum class`  value | `PascalCase` | `Integer` |
| Single Constant | `kPascalCase` | `kMaxTokens` |
| Namespace | snake_case | `trust::parser` |
| File | snake_case ≤15 chars | `token_info.hpp` |

**TrustLang: имена шаблонов.** Имя шаблона-определения (инстанцируемого в конкретные типы) РЕКОМЕНДУЕТСЯ
давать с префиксом `T` (`TBigInteger`, `TRational`) — соглашение общее для имён ШАБЛОНОВ (не привязано к
встроенным типам) и необязательное: `T…` читается как «здесь объявлено семейство/интерфейс», а конкретный
тип (инстанс шаблона) — без префикса (`BigInteger`, `Rational`).

All macro in TrustLang *.src files MUST have `@` sigil prefix, except keyword list in trust/dsl.src!

**Исключение:** макросы, перечисленные в списке ключевых слов `keywords` в `std/dsl.src`
(`if`, `else`, `while`, `match`, `try`, `catch`, `return`, `break`, …), записываются **БЕЗ**
ведущего `@` (это и есть «ключевые слова» — bare-вызовы). Все остальные макросы — с `@`.

Identifiers must be self-documenting: a name conveys meaning, units and ownership; function
names must contain a verb. Documentation lives in names, not in narrative comments: comments
explain WHY (invariant, constraint, non-obvious decision), never WHAT the code does. If a
comment restates the code, rename the identifier or extract a function instead.

### Exceptions to naming rules and automatically generated names

Naming rules do not apply to automatically generated files (such as parser.yy.*, lexeryy.*).

Enumerations in ParserToken, TokenFlag, and TokenCategory use their own naming rules.

### Automatically generated identifier names have their own prefixes

"c_" - a synonym identifier for the `extern  "C"`
"cpp_" - a synonym identifier for the `extern "C++"`
"ru_" - a transliteration of the Russian identifier using ASCII characters
"u8_" - an identifier encoding in UTF-8 using ASCII characters
"tr_" - a synonym for the Trust-lang identifier in C++

## 2. Formatting (enforced by `.clang-format`)

Formatting is applied with `clang-format`; on distributions that ship only a versioned binary use
`clang-format-<CLANG_VERSION>` (e.g. `clang-format-19`). The pre-commit hook uses `CLANG_FORMAT` (default
`clang-format`), so set `CLANG_FORMAT=clang-format-<CLANG_VERSION>` there if needed.

- Opening brace on the same line as the statement (Attach).
- Braces mandatory for all blocks - even single statements. **Это касается тел `if`/`else`/`else-if`/`for`/`while`/`do-while` из одного оператора:** всегда `{ ... }`, без «голых» однострочных веток. Например `if (x) { return; }`, а не `if (x) return;`. Включается `InsertBraces: true` в `.clang-format` (механическое проставление скобок). Правило не распространяется на сгенерированные файлы (`parser.yy.*`, `lex.yy.cpp`).
- Indent: 4 spaces, no tabs.
- Column limit: 160.
- Space before parentheses: never.
- Space after `template` keyword, no spaces inside `<>`.
- `*` and `&` align left.
- Constructor initializers: break before colon, one per line.
- Include order in `.cpp`: the matching header first, then alphabetically.
- Max empty lines: 1.
- Comments: explain WHY/constraints only; WHAT must be expressed by identifiers. Code-restating
  and multi-line narrative comments are prohibited. Язык комментария = язык окружающего файла;
  в проекте принят русский (код, идентификаторы и тексты диагностик — ASCII/English).

## 3. Prohibited

- `using namespace std` / `clang` / `llvm`.
- `using namespace` in header files.
- `#define` for constants - use `constexpr` or `enum : type` with `k` prefix for all elements.
- Ternary operators.
- C-style casts.
- Multiple function calls in conditions - store in temporaries.
- Chained calls - break into separate statements.
- `size()` in loop condition on unchanged container.

## 4. Required

- `explicit` for single-argument constructors.
- `override` for overridden virtual functions.
- `nullptr` for empty pointers.
- `auto` only when type is deducible.
- Forward declarations in headers when sufficient.
- Lambdas only directly at the call site.

## 5. Project Structure

| Type | Extension | Directory |
|---|---|---|
| C++ header | `.hpp` | `include/<component>/` |
| C header | `.h` | `include/<component>/` |
| Implementation | `.cpp` | `src/<component>/` |
| Module | `.cppm` | `include/` |
| Unit test | `.cpp` | `test/unit/` |
| Lit test | `.src` | `test/lit/` |

Header guard: `#pragma once`.

## 6. Strict compiler flags (in `CMakeLists.txt`)

C++ standard ≥ 20 (currently 23).

```
-Werror -Wold-style-cast -Wreorder -Wnon-virtual-dtor -Woverloaded-virtual 
```

- **System/external headers** (LLVM, msgpack, GMP, LIBTORCH, LLDB): included via `SYSTEM` (`-isystem`), so `-Werror` does not apply to them.
- **Generated files** (`lex.yy.cpp`): use `-Wno-old-style-cast`
- **Test binary** additionally uses `-Wno-unused-result`

## 7. Static Analysis (`.clang-tidy`)

- `modernize-use-auto`
- `cppcoreguidelines-no-malloc`
- `google-build-using-namespace`
- `bugprone-reserved-identifier`
- `misc-redundant-expression`
- `readability-identifier-naming`

Запрещено использование лямбд там, где можно без них обойтись..
Запрещено пистаь подробные комменатрии с примерами ради комментариев..
Для примеров есть документация, а код должен говорить сам за себя и комметнарии требуются только в объеме,
необходимом для понимания, если это очевидно из текущего кода
