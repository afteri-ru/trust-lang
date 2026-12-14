#include "utils/strings.hpp"

#include <gtest/gtest.h>

#include <cstddef>
#include <limits>
#include <optional>
#include <string_view>

namespace trust::utils {

namespace {
std::size_t units(std::string_view body, unsigned bits) {
    const std::optional<std::size_t> n = stringLiteralUnitCount(body, bits);
    EXPECT_TRUE(n.has_value()) << "body should classify: " << body;
    return n.value_or(std::numeric_limits<std::size_t>::max());
}
} // namespace

// Пустое тело — ноль единиц любой ширины.
TEST(StringCharLiteralTest, Empty) {
    EXPECT_EQ(units("", 8), 0u);
    EXPECT_EQ(units("", 16), 0u);
    EXPECT_EQ(units("", 32), 0u);
}

// ASCII: один байт = одна единица во всех семьях.
TEST(StringCharLiteralTest, Ascii) {
    EXPECT_EQ(units(" ", 8), 1u);
    EXPECT_EQ(units(" ", 16), 1u);
    EXPECT_EQ(units(" ", 32), 1u);
    EXPECT_EQ(units("ab", 8), 2u);
}

// Многобайтовый УЗКИЙ символ: "ё" (U+0451) — два байта UTF-8 → НЕ один :Char, но один в широких.
TEST(StringCharLiteralTest, MultibyteNarrowVsWide) {
    const std::string_view zhe = "\xD1\x91"; // U+0451
    EXPECT_EQ(units(zhe, 8), 2u);
    EXPECT_EQ(units(zhe, 16), 1u);
    EXPECT_EQ(units(zhe, 32), 1u);
}

// Не-BMP (эмодзи U+1F600): 4 байта / суррогатная пара UTF-16 / одна кодовая точка UTF-32.
TEST(StringCharLiteralTest, NonBmp) {
    const std::string_view emoji = "\xF0\x9F\x98\x80";
    EXPECT_EQ(units(emoji, 8), 4u);
    EXPECT_EQ(units(emoji, 16), 2u);
    EXPECT_EQ(units(emoji, 32), 1u);
}

// Простые escape — одна единица.
TEST(StringCharLiteralTest, SimpleEscapes) {
    EXPECT_EQ(units("\\n", 8), 1u);
    EXPECT_EQ(units("\\t", 8), 1u);
    EXPECT_EQ(units("\\\\", 8), 1u);
    EXPECT_EQ(units("\\'", 8), 1u);
    EXPECT_EQ(units("\\\"", 8), 1u);
}

// `\xhh`/`\ooo` — ОДНА единица значения (а не UTF-8-последовательность).
TEST(StringCharLiteralTest, NumericEscapes) {
    EXPECT_EQ(units("\\x41", 8), 1u);
    EXPECT_EQ(units("\\x41", 16), 1u);
    EXPECT_EQ(units("\\101", 8), 1u);
}

// `\uXXXX`/`\U...` — кодовая точка: narrow кодируется UTF-8, широкие — своими единицами.
TEST(StringCharLiteralTest, UnicodeEscapes) {
    EXPECT_EQ(units("\\u0041", 8), 1u); // 'A'
    EXPECT_EQ(units("\\u00E9", 8), 2u); // 'é' в narrow = 2 байта
    EXPECT_EQ(units("\\u00E9", 16), 1u);
    EXPECT_EQ(units("\\U0001F600", 8), 4u);
    EXPECT_EQ(units("\\U0001F600", 16), 2u);
    EXPECT_EQ(units("\\U0001F600", 32), 1u);
}

// Невалидная escape / оборванная последовательность — nullopt (без тихого fallback).
TEST(StringCharLiteralTest, Invalid) {
    EXPECT_FALSE(stringLiteralUnitCount("\\q", 8).has_value());
    EXPECT_FALSE(stringLiteralUnitCount("\\x", 8).has_value());
    EXPECT_FALSE(stringLiteralUnitCount("\\u12", 8).has_value());
}

} // namespace trust::utils