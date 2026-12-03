// Test file: trust::unicode — единый рантайм-кодек строк (строгий контракт).
// Проверяются round-trip всех кодировок, суррогатные пары UTF-16, не-BMP и явные ошибки
// контракта на невалидных последовательностях (никакой подмены U+FFFD).
#include "trust/unicode.hpp"

#include <gtest/gtest.h>
#include <stdexcept>
#include <string>

using trust::unicode::decode;
using trust::unicode::encodeUtf16;
using trust::unicode::encodeUtf32;
using trust::unicode::encodeUtf8;
using trust::unicode::encodeWide;
using trust::unicode::toNarrow;
using trust::unicode::toWide;

namespace {

// «Привет» + пробел + U+1F600 (не-BMP): 8 кодовых точек.
constexpr char32_t kGrin = 0x1F600;

} // namespace

TEST(UnicodeCodecTest, Utf8RoundTripNonBmp) {
    const std::u8string src = u8"Привет 😀";
    const auto cps = decode(src);
    ASSERT_EQ(cps.size(), 8u);
    EXPECT_EQ(cps.back(), kGrin);
    const std::u8string back = encodeUtf8(cps);
    EXPECT_EQ(std::string(back.begin(), back.end()), std::string(src.begin(), src.end()));
}

TEST(UnicodeCodecTest, Utf8StrictErrors) {
    // Overlong '/', обрыв 3-байтной последовательности, одиночный continuation,
    // суррогат, кодовая точка > U+10FFFF.
    const char* invalid[] = {"\xC0\xAF", "\xE2\x82", "\x80", "\xED\xA0\x80", "\xF4\x90\x80\x80"};
    for (const char* bad : invalid) {
        EXPECT_THROW((void)decode(std::string_view(bad)), std::runtime_error) << "input accepted: " << static_cast<const void*>(bad);
    }
}

TEST(UnicodeCodecTest, Utf16SurrogatePair) {
    const std::u16string src = u"😀";
    ASSERT_EQ(src.size(), 2u); // суррогатная пара
    const auto cps = decode(src);
    ASSERT_EQ(cps.size(), 1u);
    EXPECT_EQ(cps.front(), kGrin);
    EXPECT_EQ(encodeUtf16(cps), src);
}

TEST(UnicodeCodecTest, Utf16LoneSurrogateThrows) {
    EXPECT_THROW((void)decode(std::u16string_view(u"\xD83D", 1)), std::runtime_error); // high без low
    EXPECT_THROW((void)decode(std::u16string_view(u"\xDE00", 1)), std::runtime_error); // low без high
    EXPECT_THROW((void)decode(std::u16string_view(u"\xD83D\x0041", 2)), std::runtime_error);
}

TEST(UnicodeCodecTest, Utf32StrictErrors) {
    EXPECT_EQ(decode(U"\U0010FFFF").size(), 1u);
    trust::unicode::CodePoints tooHigh;
    tooHigh.push_back(0x110000);
    EXPECT_THROW((void)decode(std::u32string_view(tooHigh)), std::runtime_error);
    trust::unicode::CodePoints surrogate;
    surrogate.push_back(0xD800);
    EXPECT_THROW((void)decode(std::u32string_view(surrogate)), std::runtime_error);
    EXPECT_THROW((void)encodeUtf32(tooHigh), std::runtime_error);
}

TEST(UnicodeCodecTest, CrossFamilyConversions) {
    // toWide/toNarrow — единственный путь decode → encode; результат — целевое семейство.
    EXPECT_EQ(toWide(std::u8string_view(u8"ёж 😀")), std::wstring(L"ёж 😀"));
    EXPECT_EQ(toNarrow(std::wstring_view(L"ёж 😀")), std::string("ёж 😀"));
    EXPECT_EQ(toNarrow(std::u16string_view(u"ёж 😀")), std::string("ёж 😀"));
    EXPECT_EQ(toNarrow(std::u32string_view(U"ёж 😀")), std::string("ёж 😀"));
    EXPECT_EQ(encodeWide(decode(std::wstring_view(L"ёж"))), std::wstring(L"ёж"));
}

TEST(UnicodeCodecTest, InvalidWideToNarrowThrows) {
    if constexpr (sizeof(wchar_t) == 2) {
        EXPECT_THROW((void)toNarrow(std::wstring_view(L"\xD83D", 1)), std::runtime_error);
    } else {
        EXPECT_THROW((void)toNarrow(std::wstring_view(L"\xD800", 1)), std::runtime_error);
    }
}