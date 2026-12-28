// Парсер printf-формата и сверка типов аргументов.

#include "types/type_read.hpp"
#include "semantic/verify/format_check.hpp"
#include "attrs/attr_builtin.hpp"
#include "target/type_cpp_facts.hpp"
#include "types/group.hpp"
#include "types/type_system.hpp"
#include "types/names.hpp"

#include <cctype>
#include <string>
#include <string_view>
#include <vector>

namespace trust {
namespace format_check {

namespace {

// Разбор одного printf-спецификатора, начиная с `%` в позиции start. Конверсии (`*` ширины/
// точности и основная) дописываются в out (nullptr — только проверка валидности).
bool parsePrintfSpecAt(std::string_view fmt, std::size_t start, std::vector<Conversion>* out, std::size_t& endPos, std::string* error) {
    const auto fail = [&](std::string message) {
        if (error != nullptr) {
            *error = std::move(message);
        }
        return false;
    };
    std::size_t i = start + 1; // '%'
    while (i < fmt.size() && (fmt[i] == '-' || fmt[i] == '+' || fmt[i] == ' ' || fmt[i] == '#' || fmt[i] == '0')) {
        ++i;
    }
    if (i < fmt.size() && fmt[i] == '*') {
        if (out != nullptr) {
            out->push_back({Expect::Integer, '*'});
        }
        ++i;
    } else {
        while (i < fmt.size() && std::isdigit(static_cast<unsigned char>(fmt[i]))) {
            ++i;
        }
    }
    if (i < fmt.size() && fmt[i] == '.') {
        ++i;
        if (i < fmt.size() && fmt[i] == '*') {
            if (out != nullptr) {
                out->push_back({Expect::Integer, '*'});
            }
            ++i;
        } else {
            while (i < fmt.size() && std::isdigit(static_cast<unsigned char>(fmt[i]))) {
                ++i;
            }
        }
    }
    bool longModifier = false;
    if (i < fmt.size() && (fmt[i] == 'l' || fmt[i] == 'h')) {
        longModifier = fmt[i] == 'l';
        const char mod = fmt[i];
        ++i;
        if (i < fmt.size() && fmt[i] == mod) {
            ++i;
        }
    } else if (i < fmt.size() && (fmt[i] == 'L' || fmt[i] == 'z' || fmt[i] == 'j' || fmt[i] == 't')) {
        ++i;
    }
    if (i >= fmt.size()) {
        return fail("missing conversion character after format modifiers");
    }
    const char conv = fmt[i++];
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
        return fail("unknown conversion character '" + std::string(1, conv) + "'");
    }
    if (out != nullptr) {
        out->push_back({expect, conv});
    }
    endPos = i;
    return true;
}

bool hasPrintfConversion(std::string_view fmt) noexcept {
    for (std::size_t i = 0; i < fmt.size(); ++i) {
        if (fmt[i] != '%') {
            continue;
        }
        if (i + 1 < fmt.size() && fmt[i + 1] == '%') {
            ++i;
            continue;
        }
        std::size_t end = 0;
        if (parsePrintfSpecAt(fmt, i, nullptr, end, nullptr)) {
            return true;
        }
    }
    return false;
}

} // namespace

bool parse_printf_format(std::string_view fmt, std::vector<Conversion>& out, std::string* error) {
    out.clear();
    std::size_t i = 0;
    while (i < fmt.size()) {
        if (fmt[i] != '%') {
            ++i;
            continue;
        }
        if (i + 1 < fmt.size() && fmt[i + 1] == '%') {
            i += 2;
            continue;
        }
        if (i + 1 >= fmt.size()) {
            if (error != nullptr) {
                *error = "unterminated '%' at end of format string";
            }
            return false;
        }
        std::size_t end = 0;
        if (!parsePrintfSpecAt(fmt, i, &out, end, error)) {
            out.clear();
            return false;
        }
        i = end;
    }
    return true;
}

std::optional<FormatArgType> formatArgTypeFromChar(char c) noexcept {
    switch (c) {
    case '?':
        return FormatArgType::Debug;
    case 'd':
    case 'b':
    case 'B':
    case 'o':
    case 'x':
    case 'X':
        return FormatArgType::Integer;
    case 'a':
    case 'A':
    case 'e':
    case 'E':
    case 'f':
    case 'F':
    case 'g':
    case 'G':
        return FormatArgType::Float;
    case 's':
        return FormatArgType::String;
    case 'c':
        return FormatArgType::Character;
    case 'p':
        return FormatArgType::Pointer;
    default:
        return std::nullopt;
    }
}

StyleDetection detect_format_style(std::string_view fmt) {
    StyleDetection out;
    for (std::size_t i = 0; i < fmt.size(); ++i) {
        const char c = fmt[i];
        if (c == '{' || c == '}') {
            if (i + 1 < fmt.size() && fmt[i + 1] == c) {
                ++i;
                continue;
            }
            out.hasFormat = true;
        }
    }
    out.hasPrintf = hasPrintfConversion(fmt);
    return out;
}

bool arg_matches_format_type(const TypeReadModel& reg, TypeId argType, FormatArgType type) {
    if (argType == INVALID_TYPE_ID) {
        return true;
    }
    const TypeId c = reg.store().desugaredTypeId(argType);
    if (c == INVALID_TYPE_ID) {
        return true;
    }
    const TypeKind k = getTypeKind(c);
    const Group g = typeGroupOf(k);
    const bool isValue = !typeRefOf(k).has_value();
    switch (type) {
    case FormatArgType::Any:
    case FormatArgType::Debug:
        return true;
    case FormatArgType::Integer:
        return isValue && (g == Group::kIntegers || g == Group::kUnsigned || g == Group::kLogical);
    case FormatArgType::Float:
        return isValue && isFloatingGroup(g);
    case FormatArgType::String:
        return isValue && g == Group::kStrings;
    case FormatArgType::Character:
        return isValue && (g == Group::kChars || g == Group::kIntegers || g == Group::kUnsigned || g == Group::kLogical);
    case FormatArgType::Pointer:
        return !isValue || g == Group::kReftype || g == Group::kAny || c == reg.getType(type_generic::Any);
    }
    return false;
}

FormatParseResult parse_format_string(std::string_view fmt) {
    FormatParseResult res;
    const auto fail = [&](std::string message) {
        res.ok = false;
        res.error = std::move(message);
        return res;
    };
    std::size_t i = 0;
    while (i < fmt.size()) {
        const char c = fmt[i];
        if (c == '{') {
            if (i + 1 < fmt.size() && fmt[i + 1] == '{') {
                i += 2;
                continue;
            }
            std::size_t j = i + 1;
            while (j < fmt.size() && fmt[j] != '}' && fmt[j] != '{') {
                ++j;
            }
            if (j >= fmt.size() || fmt[j] != '}') {
                if (j < fmt.size() && fmt[j] == '{') {
                    return fail("dynamic width/precision in format specifier is not supported");
                }
                return fail("unmatched '{' in format string");
            }
            const std::string inner(fmt.substr(i + 1, j - i - 1));
            std::size_t colon = std::string::npos;
            for (std::size_t k = 0; k < inner.size(); ++k) {
                if (inner[k] == ':') {
                    colon = k;
                    break;
                }
            }
            const std::string argId = colon == std::string::npos ? inner : inner.substr(0, colon);
            FormatPlaceholder ph;
            ph.begin = i;
            ph.end = j + 1;
            if (argId.empty()) {
                ph.autoIndexed = true;
            } else if (argId.front() == '$') {
                ph.named = true;
                ph.name = argId.substr(1);
                if (ph.name.empty()) {
                    return fail("empty named argument placeholder '{$}'");
                }
                for (const char ch : ph.name) {
                    const bool okChar = (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '_';
                    if (!okChar) {
                        return fail("invalid named argument placeholder '{$" + ph.name + "}'");
                    }
                }
            } else {
                bool allDigits = true;
                for (const char ch : argId) {
                    if (ch < '0' || ch > '9') {
                        allDigits = false;
                        break;
                    }
                }
                if (!allDigits) {
                    return fail("invalid argument id '" + argId + "' in format string");
                }
                std::size_t idx = 0;
                for (const char ch : argId) {
                    idx = idx * 10 + static_cast<std::size_t>(ch - '0');
                }
                ph.hasExplicitIndex = true;
                ph.explicitIndex = idx;
            }
            if (colon != std::string::npos) {
                ph.spec = inner.substr(colon + 1);
                if (ph.spec.find('{') != std::string::npos || ph.spec.find('}') != std::string::npos) {
                    return fail("dynamic width/precision in format specifier is not supported");
                }
                if (!ph.spec.empty()) {
                    const char last = ph.spec.back();
                    const bool alpha = (last >= 'a' && last <= 'z') || (last >= 'A' && last <= 'Z') || last == '?';
                    if (alpha) {
                        const std::optional<FormatArgType> type = formatArgTypeFromChar(last);
                        if (!type.has_value()) {
                            return fail("invalid format type specifier '" + std::string(1, last) + "'");
                        }
                        ph.type = *type;
                    }
                }
            }
            res.placeholders.push_back(std::move(ph));
            i = j + 1;
        } else if (c == '}') {
            if (i + 1 < fmt.size() && fmt[i + 1] == '}') {
                i += 2;
                continue;
            }
            return fail("unmatched '}' in format string");
        } else {
            ++i;
        }
    }
    res.ok = true;
    return res;
}

std::string rewrite_format_string(std::string_view fmt, const FormatParseResult& parsed, const std::vector<std::size_t>& resolvedIndices) {
    EXPECT(resolvedIndices.size() == parsed.placeholders.size() && "rewrite_format_string: index count must match placeholders");
    std::string out;
    out.reserve(fmt.size() + resolvedIndices.size() * 6);
    std::size_t prev = 0;
    for (std::size_t k = 0; k < parsed.placeholders.size(); ++k) {
        const FormatPlaceholder& p = parsed.placeholders[k];
        EXPECT(p.begin >= prev && p.end <= fmt.size() && p.begin < p.end && "rewrite_format_string: invalid placeholder span");
        out.append(fmt.substr(prev, p.begin - prev));
        out += '{';
        out += std::to_string(resolvedIndices[k]);
        if (!p.spec.empty()) {
            out += ':';
            out += p.spec;
        }
        out += '}';
        prev = p.end;
    }
    out.append(fmt.substr(prev));
    return out;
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
    if (!typeRefOf(k).has_value()) {
        // StrTChar по значению (литерал '…' либо переменная выбираемого семейства).
        if (c != reg.store().desugaredTypeId(reg.store().tcharStringType())) {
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
    const bool isValue = !(typeRefOf(k).has_value());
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

FormatDeclParse parse_format_decl_args(const std::vector<std::string>* attrArgs) {
    FormatDeclParse out;
    if (attrArgs == nullptr || attrArgs->empty()) {
        return out;
    }
    std::size_t idxBase = 0;
    const std::string& first = attrArgs->at(0);
    if (first == attr::FormatPrintf) {
        out.contract.kind = FormatKind::Printf;
        idxBase = 1;
    } else {
        bool allDigits = !first.empty();
        for (const char ch : first) {
            if (ch < '0' || ch > '9') {
                allDigits = false;
                break;
            }
        }
        if (!allDigits) {
            out.error = FormatDeclError::kUnknownArgument;
            out.badArg = first;
            return out;
        }
    }
    if (attrArgs->size() > idxBase + 2) {
        out.error = FormatDeclError::kTooManyArguments;
        return out;
    }
    const auto parseIdx = [&](std::size_t rel, std::size_t def) -> std::optional<long long> {
        if (attrArgs->size() <= idxBase + rel) {
            return static_cast<long long>(def);
        }
        const std::string& s = attrArgs->at(idxBase + rel);
        if (s.empty()) {
            out.error = FormatDeclError::kNotInteger;
            return std::nullopt;
        }
        std::size_t i = 0;
        bool negative = false;
        if (s[0] == '+' || s[0] == '-') {
            negative = s[0] == '-';
            i = 1;
            if (i == s.size()) {
                out.error = FormatDeclError::kNotInteger;
                return std::nullopt;
            }
        }
        long long value = 0;
        for (; i < s.size(); ++i) {
            if (s[i] < '0' || s[i] > '9' || value > 1000000) {
                out.error = FormatDeclError::kNotInteger;
                return std::nullopt;
            }
            value = value * 10 + (s[i] - '0');
        }
        return negative ? -value : value;
    };
    const std::optional<long long> stringIdx = parseIdx(0, 1);
    if (!stringIdx.has_value()) {
        return out;
    }
    if (*stringIdx <= 0) {
        out.error = FormatDeclError::kNotPositive;
        return out;
    }
    const std::optional<long long> firstToCheck = parseIdx(1, static_cast<std::size_t>(*stringIdx) + 1);
    if (!firstToCheck.has_value()) {
        return out;
    }
    if (*firstToCheck <= 0) {
        out.error = FormatDeclError::kNotPositive;
        return out;
    }
    out.contract.stringIdx = static_cast<std::size_t>(*stringIdx);
    out.contract.firstToCheck = static_cast<std::size_t>(*firstToCheck);
    return out;
}

} // namespace format_check
} // namespace trust
