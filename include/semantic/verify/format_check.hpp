#pragma once

// Компиляйт-тайм проверка типов аргументов нативных функций на соответствие форматной
// строке printf (атрибут @[format("printf", string_index, first_to_check)] - GCC-аналог
// `__attribute__((format(...)))`). Содержит парсер printf-спецификаторов и сверку
// ожидаемой категории аргумента с фактическим типом.
// Использование (см. NameResolutionPass::typeExpr, case CallExpr):
//   vector<format_check::Conversion> convs;
//   if (format_check::parse_printf_format(fmt, convs)) {
//       for (i-я конверсия) if (!format_check::arg_matches_expect(types, targetFacts, argType, c.expect)) → diag
//   }

#include "types/type_read.hpp"
#include "types/type_id.hpp"
#include "types/typekind.hpp"

#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

namespace trust {

class TypeSystem;
/// Целевые C++-факты типа (владелец — `target`): нужен только для TChar, чья C++-проекция
/// (wchar_t/char16_t/char32_t) выбирается кодом программы; в format_check приходит узкой capability.
class TypeCppFacts;

namespace format_check {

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

/// Парсит printf-формат-строку и заполняет список конверсий в порядке потребления аргументов
/// (`%%` - литерал, аргумент не потребляет и в список не попадает). Возвращает true при
/// успехе; false - строка не является валидным printf-форматом (незакрытый '%' либо
/// неизвестный конверсионный символ).
[[nodiscard]] bool parse_printf_format(std::string_view fmt, std::vector<Conversion>& out);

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
