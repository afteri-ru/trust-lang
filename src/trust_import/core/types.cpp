#include "trust_import/types.hpp"

#include "types/names/storage_key.hpp"
#include "types/names/type_names.hpp"
#include "types/registry/builtin_core_builder.hpp"
#include "types/registry/builtin_type_core.hpp"
#include "types/type_id.hpp"
#include "utils/string_interner.hpp"

#include <cstdint>
#include <string_view>
#include <vector>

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

const trust::BuiltinTypeCore& builtinTypeCore() {
    // trust-import работает вне компиляции: ядро интернирует имена в процессный пул явно.
    static const trust::BuiltinTypeCore core = [] {
        const trust::ManualInternerScope scope;
        return trust::BuiltinCoreBuilder::build();
    }();
    return core;
}

/// Каноническое имя встроенного типа по ключу реестра: имя берётся из проекции владельца
/// (`BuiltinTypeCore::typeNames`, порядок = registry_index; TypeId — identity-view реестра).
std::optional<std::string> registryTypeName(std::string_view canonical_key) {
    const trust::BuiltinTypeCore& core = builtinTypeCore();
    const auto it = core.name_to_id.find(trust::exportedKeyOf(canonical_key));
    if (it == core.name_to_id.end()) {
        return std::nullopt;
    }
    const std::uint32_t index = trust::getRegistryIndex(it->second);
    const std::vector<std::string_view> names = core.typeNames();
    if (index == 0 || index > names.size()) {
        return std::nullopt;
    }
    return std::string(names[index - 1]);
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
    std::string_view trimmed = trim(cpp_type);
    for (;;) {
        bool stripped = false;
        for (const std::string_view keyword :
             {std::string_view("typename "), std::string_view("struct "), std::string_view("class "), std::string_view("enum ")}) {
            if (trimmed.starts_with(keyword)) {
                trimmed = trim(trimmed.substr(keyword.size()));
                stripped = true;
                break;
            }
        }
        if (!stripped) {
            break;
        }
    }
    if (trimmed.starts_with("volatile ") || trimmed.ends_with(" volatile")) {
        return std::nullopt;
    }
    while (trimmed.starts_with("::")) {
        trimmed.remove_prefix(2);
    }
    if (trimmed == "void") {
        return registryTypeName(trust::type::Void);
    }
    if (trimmed == "bool" || trimmed == "_Bool") {
        return registryTypeName(trust::type::Bool);
    }
    if (trimmed == "char") {
        return registryTypeName(trust::type::Char);
    }
    if (trimmed == "signed char") {
        return registryTypeName(trust::type::Int8);
    }
    if (trimmed == "unsigned char") {
        return registryTypeName(trust::type::UInt8);
    }
    if (trimmed == "short" || trimmed == "short int" || trimmed == "signed short" || trimmed == "signed short int") {
        return registryTypeName(trust::type::Int16);
    }
    if (trimmed == "unsigned short" || trimmed == "unsigned short int") {
        return registryTypeName(trust::type::UInt16);
    }
    if (trimmed == "int" || trimmed == "signed" || trimmed == "signed int") {
        return registryTypeName(trust::type::Int32);
    }
    if (trimmed == "unsigned" || trimmed == "unsigned int") {
        return registryTypeName(trust::type::UInt32);
    }
    if (trimmed == "long" || trimmed == "long int" || trimmed == "signed long" || trimmed == "signed long int" || trimmed == "long long" ||
        trimmed == "long long int" || trimmed == "signed long long" || trimmed == "signed long long int" || trimmed == "__int128" || trimmed == "__int128_t") {
        return registryTypeName(trust::type::Int64);
    }
    if (trimmed == "unsigned long" || trimmed == "unsigned long int" || trimmed == "unsigned long long" || trimmed == "unsigned long long int" ||
        trimmed == "std::size_t" || trimmed == "size_t" || trimmed == "unsigned __int128" || trimmed == "__uint128_t") {
        return registryTypeName(trust::type::UInt64);
    }
    if (trimmed == "float") {
        return registryTypeName(trust::type::Float32);
    }
    if (trimmed == "double" || trimmed == "long double") {
        return registryTypeName(trust::type::Float64);
    }
    if (trimmed == "std::string" || trimmed == "std::basic_string<char>") {
        return registryTypeName(trust::type::String);
    }
    if (trimmed == "std::wstring" || trimmed == "std::basic_string<wchar_t>") {
        return registryTypeName(trust::type::WString);
    }
    if (trimmed == "std::u8string" || trimmed == "std::basic_string<char8_t>") {
        return registryTypeName(trust::type::U8String);
    }
    if (trimmed == "std::u16string" || trimmed == "std::basic_string<char16_t>") {
        return registryTypeName(trust::type::U16String);
    }
    if (trimmed == "std::u32string" || trimmed == "std::basic_string<char32_t>") {
        return registryTypeName(trust::type::U32String);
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
