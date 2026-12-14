#pragma once

// Locale-independent ASCII classification of a `:Char` element (a byte).
// Replaces C ctype: no locale dependence and no UB on a negative `char` (widened via unsigned char).
// Non-ASCII bytes (>= 0x80) classify as false / are returned unchanged (conservative, deterministic).

#include <cstdint>

namespace trust {

[[nodiscard]] inline constexpr bool isAlpha(char c) noexcept {
    const auto u = static_cast<unsigned char>(c);
    return (u >= 'A' && u <= 'Z') || (u >= 'a' && u <= 'z');
}

[[nodiscard]] inline constexpr bool isDigit(char c) noexcept {
    const auto u = static_cast<unsigned char>(c);
    return u >= '0' && u <= '9';
}

[[nodiscard]] inline constexpr bool isAlnum(char c) noexcept {
    return isAlpha(c) || isDigit(c);
}

[[nodiscard]] inline constexpr bool isSpace(char c) noexcept {
    const auto u = static_cast<unsigned char>(c);
    return u == ' ' || (u >= '\t' && u <= '\r');
}

[[nodiscard]] inline constexpr char toLower(char c) noexcept {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c + ('a' - 'A')) : c;
}

[[nodiscard]] inline constexpr char toUpper(char c) noexcept {
    return (c >= 'a' && c <= 'z') ? static_cast<char>(c - ('a' - 'A')) : c;
}

[[nodiscard]] inline constexpr std::int32_t codePoint(char c) noexcept {
    return static_cast<std::int32_t>(static_cast<unsigned char>(c));
}

} // namespace trust
