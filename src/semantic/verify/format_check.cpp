// Парсер printf-формата и сверка типов аргументов.

#include "types/type_read.hpp"
#include "semantic/verify/format_check.hpp"
#include "target/type_cpp_facts.hpp"
#include "types/group.hpp"
#include "types/type_system.hpp"
#include "types/names.hpp"

#include <cctype>
#include <string_view>
#include <vector>

namespace trust {
namespace format_check {

bool parse_printf_format(std::string_view fmt, std::vector<Conversion>& out) {
    out.clear();
    std::size_t i = 0;
    while (i < fmt.size()) {
        if (fmt[i] != '%') {
            ++i;
            continue;
        }
        if (i + 1 >= fmt.size()) {
            return false; // незакрытый '%' в конце
        }
        ++i; // '%'
        if (fmt[i] == '%') {
            ++i; // %% - литерал, аргумент не потребляет
            continue;
        }
        // Флаги: -+ #0
        while (i < fmt.size() && (fmt[i] == '-' || fmt[i] == '+' || fmt[i] == ' ' || fmt[i] == '#' || fmt[i] == '0')) {
            ++i;
        }
        // Ширина: '*' или десятичные цифры.
        if (i < fmt.size() && fmt[i] == '*') {
            ++i;
        } else {
            while (i < fmt.size() && std::isdigit(static_cast<unsigned char>(fmt[i]))) {
                ++i;
            }
        }
        // Точность: '.' + ('*' или цифры).
        if (i < fmt.size() && fmt[i] == '.') {
            ++i;
            if (i < fmt.size() && fmt[i] == '*') {
                ++i;
            } else {
                while (i < fmt.size() && std::isdigit(static_cast<unsigned char>(fmt[i]))) {
                    ++i;
                }
            }
        }
        // Length-модификаторы: hh h l ll L z j t.
        bool longModifier = false;
        if (i < fmt.size() && (fmt[i] == 'l' || fmt[i] == 'h')) {
            longModifier = fmt[i] == 'l';
            ++i;
            if (i < fmt.size() && fmt[i] == (fmt[i - 1] == 'l' ? 'l' : 'h')) {
                ++i;
            }
        } else if (i < fmt.size() && (fmt[i] == 'L' || fmt[i] == 'z' || fmt[i] == 'j' || fmt[i] == 't')) {
            ++i;
        }
        if (i >= fmt.size()) {
            return false; // после модификаторов нет конверсионного символа
        }
        const char conv = fmt[i];
        ++i;
        Expect expect;
        switch (conv) {
        case 'd':
        case 'i':
        case 'c':
            expect = Expect::Integer;
            break;
        case 'u':
        case 'o':
        case 'x':
        case 'X':
            expect = Expect::Unsigned;
            break;
        case 'f':
        case 'F':
        case 'e':
        case 'E':
        case 'g':
        case 'G':
        case 'a':
        case 'A':
            expect = Expect::Float;
            break;
        case 's':
            expect = longModifier ? Expect::StrWChar : Expect::StrChar;
            break;
        case 'p':
        case 'n':
            expect = Expect::Pointer;
            break;
        default:
            return false; // неизвестный конверсионный символ
        }
        out.push_back({expect, conv});
    }
    return true;
}

std::optional<std::string_view> tcharCppElementOf(const TypeReadModel& reg, const TypeCppFacts& typeFacts, TypeId argType) {
    if (argType == INVALID_TYPE_ID) {
        return std::nullopt;
    }
    const TypeId c = reg.store().desugaredTypeId(argType);
    if (c == INVALID_TYPE_ID) {
        return std::nullopt;
    }
    const TypeKind k = getTypeKind(c);
    const TypeId tchar = reg.store().desugaredTypeId(reg.getType(type::TChar));
    if (typeRefOf(k) == RefType::kValue) {
        // StrTChar по значению (литерал '…' либо переменная выбираемого семейства).
        if (c != reg.store().desugaredTypeId(reg.getType(type::StrTChar))) {
            return std::nullopt;
        }
    } else if (typeRefOf(k) == RefType::kPtr) {
        // ptr<const TChar> (результат c_str()/data()).
        if (reg.store().desugaredTypeId(reg.store().getPointeeType(c)) != tchar) {
            return std::nullopt;
        }
    } else {
        return std::nullopt;
    }
    // C++-проекция TChar — целевой факт (владелец `target`); пусто — реализация не загружена.
    const std::string_view cpp = typeFacts.cppNameOf(reg.store().cppFactsKeyOf(tchar));
    if (cpp.empty()) {
        return std::nullopt;
    }
    return cpp;
}

bool arg_matches_expect(const TypeReadModel& reg, const TypeCppFacts& typeFacts, TypeId argType, Expect expect) {
    if (argType == INVALID_TYPE_ID) {
        return true; // выражение без выведенного типа - не проверяем
    }
    const TypeId c = reg.store().desugaredTypeId(argType);
    if (c == INVALID_TYPE_ID) {
        return true;
    }
    const TypeKind k = getTypeKind(c);
    const Group g = typeGroupOf(k);
    const bool isValue = (typeRefOf(k) == RefType::kValue);
    switch (expect) {
    case Expect::Integer:
        // Любое целое по значению (числовые группы). %c - целый аргумент.
        return isValue && (g == Group::kIntegers || g == Group::kUnsigned);
    case Expect::Unsigned:
        return isValue && g == Group::kUnsigned;
    case Expect::Float:
        return isValue && isFloatingGroup(g);
    case Expect::StrChar: {
        // %s - C-строка `const char*`: указатель (kPtr) на элемент байтовой строки Char.
        // StrChar (std::string) напрямую в printf %s передать нельзя - нужен .c_str() или
        // строковый литерал (уже const char*); литерал обрабатывается отдельно в checkFormatArgs.
        // Pointee сверяется с КОНКРЕТНЫМ типом `Char` (группа kChars включает все символьные семейства).
        if (isValue || typeRefOf(k) != RefType::kPtr) {
            return false;
        }
        const TypeId pointee = reg.store().getPointeeType(c);
        return reg.store().desugaredTypeId(pointee) == reg.store().desugaredTypeId(reg.getType(type::Char));
    }
    case Expect::StrWChar: {
        // %ls - широкая C-строка `const wchar_t*`: указатель (kPtr) на элемент WChar.
        if (isValue || typeRefOf(k) != RefType::kPtr) {
            return false;
        }
        const TypeId pointee = reg.store().desugaredTypeId(reg.store().getPointeeType(c));
        if (pointee == reg.store().desugaredTypeId(reg.getType(type::WChar))) {
            return true;
        }
        // TChar: `%ls` требует wchar_t; проекция выбирается программой (provider-модуль) и читается
        // у владельца целевых фактов — u16/u32-проекция несовместима с wchar_t*.
        const std::optional<std::string_view> tcharProjection = tcharCppElementOf(reg, typeFacts, c);
        return tcharProjection.has_value() && *tcharProjection == "wchar_t";
    }
    case Expect::Pointer:
        // %p: ссылочный/указательный тип либо динамический (Any).
        return g == Group::kReftype || !isValue || c == reg.getType(type_generic::Any);
    }
    return false;
}

} // namespace format_check
} // namespace trust
