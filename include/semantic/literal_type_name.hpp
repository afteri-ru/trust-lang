// Единственное именованное правило «синтаксическое написание литерала → имя базового типа».
// Публичный API компонента `semantic`: типизация AST (`literalType`) и потребители без узла AST
// (неполный буфер LSP) читают одно правило, а не переклассифицируют текст повторно.
#pragma once

#include "types/names.hpp"

#include <optional>
#include <string_view>

namespace trust {

/// Базовый тип литерала по написанию (без AST/реестра). nullopt — написание не литерал.
/// Одинарные кавычки — широкая строка (StrWide), двойные — узкая (StrChar).
[[nodiscard]] inline std::optional<std::string_view> literalTypeNameOfText(std::string_view text) {
    if (text.empty()) {
        return std::nullopt;
    }
    const char first = text.front();
    if (first == '"') {
        return type::StrChar;
    }
    if (first == '\'') {
        return type::StrWide;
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