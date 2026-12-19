#pragma once

// Компиляйт-тайм проверка форматных строк и аргументов: архетипы `printf`
// (`@[format("printf", [string_idx], [first_to_check])@]` — GCC-аналог
// `__attribute__((format(...)))`) и `std::format` (`@[format@]`/`@[format(1,2)@]`), а также
// строковый литерал-вызов. Владелец разбора, пересчёта именованных плейсхолдеров в позиционные
// индексы, сопоставления типов и обнаружения способа по содержимому литерала.

#include "types/type_read.hpp"
#include "types/type_id.hpp"
#include "types/typekind.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace trust {

class TypeSystem;
/// Целевые C++-факты типа (владелец — `target`): нужен только для TChar, чья C++-проекция
/// (wchar_t/char16_t/char32_t) выбирается кодом программы; в format_check приходит узкой capability.
class TypeCppFacts;

namespace format_check {

/// Способ форматирования (не связан с типом строки/параметра; задаётся явным атрибутом
/// на функции либо выводится из содержимого строкового литерала). `printf` — единственный
/// нестандартный архетип (требует строкового параметра `"printf"`); стиль `std::format` —
/// атрибут без архетипа (`@[format@]` / числовые индексы).
enum class FormatKind : uint8_t {
    Printf,
    Format,
};

// Ожидаемая категория printf-аргумента (по спецификатору + length-модификатору).
/// Единый источник: X-макрос генерирует и enum, и читаемые имена (formatExpectName ниже).
#define TRUST_FORMAT_EXPECT_NAMES(O)                      \
    /* %d %i (и %c) - целочисленный аргумент */           \
    O(Integer, "integer")                                 \
    /* %u %o %x %X - беззнаковое целое */                 \
    O(Unsigned, "unsigned integer")                       \
    /* %f %e %g %a - плавающий */                         \
    O(Float, "floating point")                            \
    /* %s - узкая строка (C-строка, const char*) */       \
    O(StrChar, "string")                                  \
    /* %ls - широкая строка (C-строка, const wchar_t*) */ \
    O(StrWChar, "wide string")                            \
    /* %p (%n) - указатель */                             \
    O(Pointer, "pointer")

enum class Expect : uint8_t {
#define TRUST_FORMAT_EXPECT_ENUM(name, text) name,
    TRUST_FORMAT_EXPECT_NAMES(TRUST_FORMAT_EXPECT_ENUM)
#undef TRUST_FORMAT_EXPECT_ENUM
};

// Один printf-конверсионный спецификатор, потребляющий аргумент.
struct Conversion {
    Expect expect; ///< ожидаемая категория аргумента
    char conv;     ///< конверсионный символ (для диагностики)
};

/// Разбор printf-формата: `%%` — литерал; `*` (ширина/точность) добавляет запись
/// `Expect::Integer` с `conv == '*'`. `error` — текст причины при неуспехе.
[[nodiscard]] bool parse_printf_format(std::string_view fmt, std::vector<Conversion>& out, std::string* error = nullptr);

/// Тип-спецификатор format-строки (ТИПИЗИРОВАННЫЙ идентификатор; символ грамматики — производная).
enum class FormatArgType : uint8_t {
    Any,       ///< спецификатор без типа (любой форматируемый тип)
    Debug,     ///< `?` (отладочная форма)
    Integer,   ///< `d`, `b`, `B`, `o`, `x`, `X`
    Float,     ///< `a`, `A`, `e`, `E`, `f`, `F`, `g`, `G`
    String,    ///< `s`
    Character, ///< `c`
    Pointer,   ///< `p`
};

/// Единственный разбор символа типа-спецификатора (nullopt — неизвестный символ).
[[nodiscard]] std::optional<FormatArgType> formatArgTypeFromChar(char c) noexcept;

/// Один плейсхолдер формата `std::format` (`{...}`) с его span'ом в исходной строке.
struct FormatPlaceholder {
    bool autoIndexed = false;      ///< `{}` без идентификатора аргумента
    bool hasExplicitIndex = false; ///< `{N...}` — явный позиционный индекс
    std::size_t explicitIndex = 0;
    bool named = false; ///< `{$name...}` — именованный аргумент
    std::string name;
    std::string spec; ///< текст спецификатора (после ':', без самой ':')
    FormatArgType type = FormatArgType::Any;
    std::size_t begin = 0; ///< начало `{...}` в формат-строке
    std::size_t end = 0;   ///< конец `{...}` (за закрывающей `}`)
};

/// Результат разбора format-строки.
struct FormatParseResult {
    bool ok = false;
    std::string error;
    std::vector<FormatPlaceholder> placeholders;
};

/// Разбирает строку формата `std::format` ({fmt}-совместимая грамматика):
/// `{{`/`}}`, `{arg-id[:spec]}`, arg-id = `N` | `$name` | пусто; спецификатор формата с
/// типом-спецификатором. Вложенные поля (динамическая ширина/точность) не поддерживаются —
/// явная диагностика. Невалидная строка — `ok=false` с текстом ошибки.
[[nodiscard]] FormatParseResult parse_format_string(std::string_view fmt);

/// Разбор `@[format(...)]` на объявлении функции: формат-строка — ЛЮБОЙ аргумент объявления,
/// её позиция задаётся декларацией (1-based `stringIdx`/`firstToCheck`, как GCC format-attribute).
/// `stringIdx` по умолчанию 1; `firstToCheck` по умолчанию `stringIdx + 1` (следующий за форматом).
enum class FormatDeclError : uint8_t {
    kNone,
    kUnknownArgument,  ///< первый аргумент — не `"printf"` и не числовой индекс
    kTooManyArguments, ///< больше двух индексов после архетипа
    kNotInteger,       ///< индекс не целое число
    kNotPositive,      ///< индекс < 1
};

/// Декларация формата на объявлении функции (архетип и 1-based позиции аргументов).
struct FormatDeclContract {
    FormatKind kind{FormatKind::Format};
    std::size_t stringIdx{1};
    std::size_t firstToCheck{2};
};

/// Результат разбора аргументов `@[format(...)]` объявления.
struct FormatDeclParse {
    FormatDeclContract contract;
    FormatDeclError error{FormatDeclError::kNone};
    std::string badArg; ///< текст невалидного аргумента (для kUnknownArgument)
};

/// ЕДИНЫЙ разбор аргументов `@[format(...)]` объявления (`attr::Format`): архетип (`"printf"` или
/// числовые индексы = `std::format`) и 1-based индексы `stringIdx`/`firstToCheck`.
/// `attrArgs == nullptr`/пусто — `std::format`, индексы 1 и 2.
[[nodiscard]] FormatDeclParse parse_format_decl_args(const std::vector<std::string>* attrArgs);

/// Перестраивает format-строку с ЯВНЫМИ позиционными индексами для каждого плейсхолдера
/// (`{N}` / `{N:spec}`); `resolvedIndices` параллелен `parsed.placeholders`. Границы
/// плейсхолдеров — span'ы парсера (повторного разбора строки нет). Единственный владелец пересчёта.
[[nodiscard]] std::string rewrite_format_string(std::string_view fmt, const FormatParseResult& parsed, const std::vector<std::size_t>& resolvedIndices);

/// Совместимость типа аргумента с типом-спецификатором format-строки (`Any` — любой
/// форматируемый тип). INVALID-тип не проверяется → true.
[[nodiscard]] bool arg_matches_format_type(const TypeReadModel& reg, TypeId argType, FormatArgType type);

/// Обнаружение стиля по содержимому строкового литерала: наличие реальных плейсхолдеров
/// `{...}`/`{$name}` (format) и printf-конверсий `%...` (printf). Экранированные `{{`/`}}`/`%%`
/// плейсхолдерами не считаются.
struct StyleDetection {
    bool hasFormat = false;
    bool hasPrintf = false;
};
[[nodiscard]] StyleDetection detect_format_style(std::string_view fmt);

/// Соответствует ли фактический тип аргумента ожидаемой категории printf-конверсии.
/// INVALID-тип (выражение без выведенного типа) не проверяется → true.
/// `typeFacts` — целевые C++-факты типа: для `%ls` по TChar нужна фактическая C++-проекция элемента
/// (`TChar` не имеет встроенного C++-имени; выбор задаёт provider-модуль программы).
[[nodiscard]] bool arg_matches_expect(const TypeReadModel& reg, const TypeCppFacts& typeFacts, TypeId argType, Expect expect);

/// C++-проекция TChar-аргумента (`StrTChar` по значению либо `ptr<const TChar>`) как имя C++-элемента
/// (`wchar_t`/`char16_t`/`char32_t`); `nullopt` — аргумент не TChar-семейства либо проекция не задана.
[[nodiscard]] std::optional<std::string_view> tcharCppElementOf(const TypeReadModel& reg, const TypeCppFacts& typeFacts, TypeId argType);

} // namespace format_check

// Человекочитаемое имя ожидаемой категории printf-аргумента (текст диагностики).
// Недопустимое значение enum — внутренняя ошибка (FAULT).
inline const char* formatExpectName(format_check::Expect expect) {
    using format_check::Expect;
    switch (expect) {
#define TRUST_FORMAT_EXPECT_CASE(name, text) \
    case Expect::name:                       \
        return text;
        TRUST_FORMAT_EXPECT_NAMES(TRUST_FORMAT_EXPECT_CASE)
#undef TRUST_FORMAT_EXPECT_CASE
    }
    FAULT("unknown Expect value {}", static_cast<int>(expect));
}

} // namespace trust
