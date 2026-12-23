// test/unit/utils/ident_codec_test.cpp
// [fact.canonicalizer]: ЕДИНЫЙ обратимый кодек C++-идентификатора (utils::encodeIdent/decodeIdent).
// Три формы: безопасное ASCII — тождество; полностью русское имя — `ru_`-транслитерация;
// прочее небезопасное (не-ASCII, keyword, похожее на маркер) — `u_` + hex-пары без разделителей.
#include "utils/strings/strings_names.hpp"

#include <gtest/gtest.h>

#include <string>
#include <vector>

namespace trust {
namespace {

using trust::utils::decodeIdent;
using trust::utils::encodeIdent;
using trust::utils::kRuIdentMarker;
using trust::utils::kUtfIdentMarker;

TEST(IdentCodec, AsciiIdentity) {
    for (const char* n : {"abc", "a1_b", "Z"}) {
        EXPECT_EQ(encodeIdent(n), n) << n;
        EXPECT_EQ(decodeIdent(n), n) << n;
    }
    EXPECT_EQ(encodeIdent(""), "");
    EXPECT_EQ(decodeIdent(""), "");
}

TEST(IdentCodec, NonAsciiAndSpecialRoundsTrip) {
    // Неплейн-символы, начало с маркера, C++-ключевое слово — кодируются и обратимы.
    const std::vector<std::string> names = {"$x", "a-b", "имя", "_u_escape", "class", "with space", "3d", "日本", "user_имя"};
    for (const std::string& n : names) {
        const std::string enc = encodeIdent(n);
        EXPECT_EQ(decodeIdent(enc), n) << n << " -> " << enc;
    }
    // Неплейн-имя действительно кодируется (не остаётся как есть) и несёт маркер `u_`.
    EXPECT_NE(encodeIdent("$x"), "$x");
    EXPECT_EQ(encodeIdent("$x").rfind(std::string(kUtfIdentMarker), 0), 0u);
}

TEST(IdentCodec, FullyRussianUsesTransliteration) {
    // Полностью русское имя -> `ru_` + обратимая транслитерация (не `u_`-hex).
    EXPECT_EQ(encodeIdent("привет"), "ru_privet");
    EXPECT_EQ(decodeIdent(encodeIdent("привет")), "привет");
    // Регистр сохраняется.
    EXPECT_EQ(encodeIdent("Привет"), "ru_Privet");
    EXPECT_EQ(decodeIdent(encodeIdent("Привет")), "Привет");
    // Все диграфы/спецкоды обратимы.
    for (const char* name : {"ёж", "мышь", "щука", "объём", "съезд", "юля", "яд", "этак", "цыган"}) {
        const std::string enc = encodeIdent(name);
        EXPECT_EQ(enc.rfind(std::string(kRuIdentMarker), 0), 0u) << name;
        EXPECT_EQ(decodeIdent(enc), name) << name << " -> " << enc;
    }
    // Неоднозначные пары различимы (главный риск диграфов): «ж»/«зх», «щ»/«шч».
    EXPECT_NE(encodeIdent("ж"), encodeIdent("зх"));
    EXPECT_EQ(decodeIdent(encodeIdent("зх")), "зх");
    EXPECT_NE(encodeIdent("щ"), encodeIdent("шч"));
    EXPECT_EQ(decodeIdent(encodeIdent("шч")), "шч");
}

TEST(IdentCodec, NamedMarkersRoundTrip) {
    // ASCII-имена, похожие на маркеры, экранируются `u_`-hex-схемой (иначе декод был бы неверен).
    for (const char* name : {"u_x", "ru_name", "u_AB", "ru_"}) {
        const std::string enc = encodeIdent(name);
        EXPECT_EQ(enc.rfind(std::string(kUtfIdentMarker), 0), 0u) << name;
        EXPECT_EQ(decodeIdent(enc), name) << name << " -> " << enc;
    }
}

} // namespace
} // namespace trust
