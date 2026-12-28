// Единственное именованное правило «синтаксическое написание литерала → имя базового типа».
// Публичный API компонента `semantic`: типизация AST (`literalType`) и потребители без узла AST
// (неполный буфер LSP) читают одно правило, а не переклассифицируют текст повторно.
#pragma once

#include "types/names.hpp"

#include <optional>
#include <string_view>

namespace trust {

/// Базовый тип литерала по написанию (без AST/реестра). nullopt — написание не литерал.
/// Строки: префикс определяет семейство — `"…"` → std::string, `u8"…"` → std::u8string, `u"…"` → std::u16string,
/// `U"…"` → std::u32string, `L"…"` → std::wstring, `'…'` → std::basic_string<TChar> (выбираемое семейство TChar).
[[nodiscard]] inline std::optional<std::string_view> literalTypeNameOfText(std::string_view text) {
    if (text.empty()) {
        return std::nullopt;
    }
    const char first = text.front();
    // Raw-формы lexer'а: R"…/R'…, u8R…/U8R… (StrChar8), uR…/UR… (UTF-16/32), LR… (wide).
    if (text.size() >= 2 && text[0] == 'R' && (text[1] == '"' || text[1] == '\'')) {
        return text[1] == '"' ? std::optional<std::string_view>(type::String) : std::optional<std::string_view>(type::TCharString);
    }
    if (text.size() >= 4 && (text[0] == 'u' || text[0] == 'U') && text[1] == '8' && text[2] == 'R' && (text[3] == '"' || text[3] == '\'')) {
        return type::U8String;
    }
    if (text.size() >= 3 && (text[0] == 'u' || text[0] == 'U') && text[1] == 'R' && (text[2] == '"' || text[2] == '\'')) {
        return text[0] == 'u' ? std::optional<std::string_view>(type::U16String) : std::optional<std::string_view>(type::U32String);
    }
    if (text.size() >= 3 && text[0] == 'L' && text[1] == 'R' && (text[2] == '"' || text[2] == '\'')) {
        return type::WString;
    }
    if (first == '"') {
        return type::String;
    }
    if (first == '\'') {
        return type::TCharString;
    }
    if (text.size() >= 3 && text.substr(0, 2) == "u8" && text[2] == '"') {
        return type::U8String;
    }
    if (text.size() >= 2 && text[0] == 'u' && text[1] == '"') {
        return type::U16String;
    }
    if (text.size() >= 2 && text[0] == 'U' && text[1] == '"') {
        return type::U32String;
    }
    if (text.size() >= 2 && text[0] == 'L' && text[1] == '"') {
        return type::WString;
    }
    std::string_view digits = text;
    if (first == '-') {
        if (text.size() < 2) {
            return std::nullopt;
        }
        digits.remove_prefix(1);
    }
    const char lead = digits.front();
    if (lead >= '0' && lead <= '9') {
        if (digits.find('\\') != std::string_view::npos) {
            return type::Rational;
        }
        if (digits.find('.') != std::string_view::npos) {
            return type::Float64;
        }
        return type::Int64; // целочисленный литерал хранится как Int64 (`Integer` — его алиас)
    }
    if (text == "true" || text == "false" || text == "yes" || text == "no") {
        return type::Bool;
    }
    return std::nullopt;
}

} // namespace trust