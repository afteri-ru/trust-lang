#include "trust_import/types.hpp"

#include <string_view>

namespace trust_import {
namespace {

std::string_view trim(std::string_view text) {
    while (!text.empty() && text.front() == ' ') {
        text.remove_prefix(1);
    }
    while (!text.empty() && text.back() == ' ') {
        text.remove_suffix(1);
    }
    return text;
}

/// Канонические имена встроенных типов TrustLang — источник: include/types/names/type_names.hpp.
/// Разрядность берётся из C++-типа как напечатал clang (LP64: `long` = 64 бита).
bool isNamedTrustType(std::string_view text) {
    if (text.empty()) {
        return false;
    }
    const unsigned char first = static_cast<unsigned char>(text.front());
    if (!((first >= 'A' && first <= 'Z') || (first >= 'a' && first <= 'z') || first == '_')) {
        return false;
    }
    int angle_depth = 0;
    for (const char character : text) {
        if (character == '<') {
            ++angle_depth;
        } else if (character == '>') {
            --angle_depth;
            if (angle_depth < 0) {
                return false;
            }
        } else if (character == ':' || character == '_' || character == ' ' || character == ',' || (character >= 'A' && character <= 'Z') ||
                   (character >= 'a' && character <= 'z') || (character >= '0' && character <= '9')) {
            continue;
        } else {
            return false;
        }
    }
    return angle_depth == 0;
}

std::optional<std::string> scalarTrustType(std::string_view cpp_type) {
    if (cpp_type == "void") {
        return "Void";
    }
    if (cpp_type == "bool" || cpp_type == "_Bool") {
        return "Bool";
    }
    if (cpp_type == "char") {
        return "Char";
    }
    if (cpp_type == "signed char") {
        return "Int8";
    }
    if (cpp_type == "unsigned char") {
        return "UInt8";
    }
    if (cpp_type == "short" || cpp_type == "short int" || cpp_type == "signed short" || cpp_type == "signed short int") {
        return "Int16";
    }
    if (cpp_type == "unsigned short" || cpp_type == "unsigned short int") {
        return "UInt16";
    }
    if (cpp_type == "int" || cpp_type == "signed" || cpp_type == "signed int") {
        return "Int32";
    }
    if (cpp_type == "unsigned" || cpp_type == "unsigned int") {
        return "UInt32";
    }
    if (cpp_type == "long" || cpp_type == "long int" || cpp_type == "signed long" || cpp_type == "signed long int" || cpp_type == "long long" ||
        cpp_type == "long long int" || cpp_type == "signed long long" || cpp_type == "signed long long int" || cpp_type == "__int128" ||
        cpp_type == "__int128_t") {
        return "Int64";
    }
    if (cpp_type == "unsigned long" || cpp_type == "unsigned long int" || cpp_type == "unsigned long long" || cpp_type == "unsigned long long int" ||
        cpp_type == "std::size_t" || cpp_type == "size_t" || cpp_type == "unsigned __int128" || cpp_type == "__uint128_t") {
        return "UInt64";
    }
    if (cpp_type == "float") {
        return "Float32";
    }
    if (cpp_type == "double" || cpp_type == "long double") {
        return "Float64";
    }
    if (cpp_type == "std::string" || cpp_type == "std::basic_string<char>") {
        return "StrChar";
    }
    if (cpp_type == "std::wstring" || cpp_type == "std::basic_string<wchar_t>") {
        return "StrWChar";
    }
    std::string_view trimmed = trim(cpp_type);
    for (const std::string_view keyword : {std::string_view("typename "), std::string_view("struct "), std::string_view("class "), std::string_view("enum ")}) {
        if (trimmed.starts_with(keyword)) {
            trimmed = trim(trimmed.substr(keyword.size()));
        }
    }
    if (trimmed.starts_with("volatile ") || trimmed.ends_with(" volatile")) {
        return std::nullopt;
    }
    while (trimmed.starts_with("::")) {
        trimmed.remove_prefix(2);
    }
    if (isNamedTrustType(trimmed)) {
        return std::string(trimmed);
    }
    return std::nullopt;
}

std::optional<std::string> mappedType(std::string_view cpp_type, bool allow_reference);

std::optional<std::string> qualifiedTrustType(std::string_view cpp_type, bool allow_reference, bool pointee_const) {
    const std::optional<std::string> pointee = mappedType(cpp_type, allow_reference);
    if (!pointee.has_value()) {
        return std::nullopt;
    }
    if (pointee_const && pointee->find('^') == std::string::npos && pointee->find("@[") == std::string::npos) {
        return *pointee + "^";
    }
    return pointee;
}

/// Разбор квалификаторов/вида: `const` относится к pointee (для `T*`/`T&`), ссылка/указатель
/// выражаются видом `reftype`; многоуровневые указатели и `volatile` не выражаются.
std::optional<std::string> mappedType(std::string_view cpp_type, bool allow_reference) {
    std::string_view rest = trim(cpp_type);
    bool pointee_const = false;
    while (rest.starts_with("const ")) {
        pointee_const = true;
        rest = trim(rest.substr(6));
    }
    if (!rest.empty() && rest.back() == '&') {
        if (!allow_reference) {
            return std::nullopt;
        }
        const bool rvalue = rest.size() >= 2 && rest[rest.size() - 2] == '&';
        rest.remove_suffix(rvalue ? 2 : 1);
        rest = trim(rest);
        if (!rest.empty() && rest.back() == '&') {
            return std::nullopt; // `T&&&` невозможно; защита от остаточного `&`
        }
        const std::optional<std::string> target = qualifiedTrustType(rest, /*allow_reference=*/false, pointee_const);
        if (!target.has_value()) {
            return std::nullopt;
        }
        return std::string("@[reftype(\"") + (rvalue ? "rref" : "ref") + "\")@] " + *target;
    }
    if (!rest.empty() && rest.back() == '*') {
        rest.remove_suffix(1);
        rest = trim(rest);
        if (!rest.empty() && (rest.back() == '*' || rest.back() == '&')) {
            return std::nullopt; // многоуровневый указатель/ссылка на указатель не выражаются
        }
        const std::optional<std::string> target = qualifiedTrustType(rest, /*allow_reference=*/false, pointee_const);
        if (!target.has_value()) {
            return std::nullopt;
        }
        return "@[reftype(\"ptr\")@] " + *target;
    }
    return scalarTrustType(rest);
}

} // namespace

std::optional<std::string> trustTypeOf(std::string_view cpp_type) {
    return mappedType(cpp_type, /*allow_reference=*/false);
}

std::optional<std::string> trustParamTypeOf(std::string_view cpp_type) {
    return mappedType(cpp_type, /*allow_reference=*/true);
}

std::optional<std::string> trustFieldTypeOf(std::string_view cpp_type) {
    return mappedType(cpp_type, /*allow_reference=*/true);
}

} // namespace trust_import
