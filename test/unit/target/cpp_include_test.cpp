// Разбор `@[include(...)@]` и эффективное окно стандарта объявления (`target/cpp_include.hpp`) —
// единый владелец окна заголовка и авто-вывода `@[cpp_std@]` из `@[include@]` ([fact.owner]/[target.facts-owner]).
#include <gtest/gtest.h>

#include "target/cpp_include.hpp"
#include "target/cpp_standard.hpp"

using namespace trust;

TEST(CppInclude, ParseHeaderOnlyHasEmptyWindow) {
    const std::vector<CppIncludeEntry> entries = parseIncludeEntries({"<vector>"});
    ASSERT_EQ(entries.size(), 1u);
    EXPECT_EQ(entries[0].header, "<vector>");
    EXPECT_TRUE(entries[0].window.empty());
}

TEST(CppInclude, ParseHeaderWithMin) {
    const std::vector<CppIncludeEntry> entries = parseIncludeEntries({"@stdlib/iterator.hpp", "c++20"});
    ASSERT_EQ(entries.size(), 1u);
    EXPECT_EQ(entries[0].header, "@stdlib/iterator.hpp");
    ASSERT_TRUE(entries[0].window.min.has_value());
    EXPECT_EQ(*entries[0].window.min, CppStandard::Cpp20);
    EXPECT_FALSE(entries[0].window.removed.has_value());
}

TEST(CppInclude, ParseHeaderWithRemoved) {
    const std::vector<CppIncludeEntry> entries = parseIncludeEntries({"old.h", "c++11", "c++17"});
    ASSERT_EQ(entries.size(), 1u);
    ASSERT_TRUE(entries[0].window.min.has_value());
    ASSERT_TRUE(entries[0].window.removed.has_value());
    EXPECT_EQ(*entries[0].window.min, CppStandard::Cpp11);
    EXPECT_EQ(*entries[0].window.removed, CppStandard::Cpp17);
}

TEST(CppInclude, MultipleHeadersShareTheAttributeWindow) {
    const std::vector<CppIncludeEntry> entries = parseIncludeEntries({"a.h", "b.h", "c++17"});
    ASSERT_EQ(entries.size(), 2u);
    EXPECT_EQ(entries[0].header, "a.h");
    EXPECT_EQ(entries[1].header, "b.h");
    ASSERT_TRUE(entries[0].window.min.has_value());
    EXPECT_EQ(*entries[0].window.min, CppStandard::Cpp17);
    EXPECT_EQ(*entries[1].window.min, CppStandard::Cpp17);
}

TEST(CppInclude, ActiveAtWindowBounds) {
    const std::vector<CppIncludeEntry> entries = parseIncludeEntries({"h", "c++17", "c++20"});
    ASSERT_EQ(entries.size(), 1u);
    EXPECT_FALSE(cppIncludeActiveAt(entries[0], CppStandard::Cpp14));
    EXPECT_TRUE(cppIncludeActiveAt(entries[0], CppStandard::Cpp17));
    EXPECT_FALSE(cppIncludeActiveAt(entries[0], CppStandard::Cpp20));
    EXPECT_FALSE(cppIncludeActiveAt(entries[0], CppStandard::Cpp23));
    // Неизвестный целевой стандарт окно не фильтрует (заголовок сохраняется).
    EXPECT_TRUE(cppIncludeActiveAt(entries[0], std::nullopt));
}

TEST(CppInclude, EffectiveWindowExplicitCppStdWins) {
    const std::vector<std::string> cppStd{"c++20"};
    const std::vector<std::string> include{"h", "c++11"};
    const CppStdWindow window = effectiveDeclStdWindow(&cppStd, &include);
    ASSERT_TRUE(window.min.has_value());
    EXPECT_EQ(*window.min, CppStandard::Cpp20);
    EXPECT_FALSE(window.removed.has_value());
}

TEST(CppInclude, EffectiveWindowDerivedFromInclude) {
    const std::vector<std::string> include{"h", "c++17"};
    const CppStdWindow window = effectiveDeclStdWindow(nullptr, &include);
    ASSERT_TRUE(window.min.has_value());
    EXPECT_EQ(*window.min, CppStandard::Cpp17);
}

TEST(CppInclude, EffectiveWindowEmptyWithoutAnyStandard) {
    EXPECT_TRUE(effectiveDeclStdWindow(nullptr, nullptr).empty());
    const std::vector<std::string> include{"h"};
    EXPECT_TRUE(effectiveDeclStdWindow(nullptr, &include).empty());
}

TEST(CppInclude, EmptyExplicitCppStdArgDerivesFromInclude) {
    const std::vector<std::string> cppStd{""};
    const std::vector<std::string> include{"h", "c++20"};
    const CppStdWindow window = effectiveDeclStdWindow(&cppStd, &include);
    ASSERT_TRUE(window.min.has_value());
    EXPECT_EQ(*window.min, CppStandard::Cpp20);
}

TEST(CppInclude, LooksLikeCppStandard) {
    EXPECT_TRUE(looksLikeCppStandard("c++20"));
    EXPECT_FALSE(looksLikeCppStandard("<vector>"));
    EXPECT_FALSE(looksLikeCppStandard("@stdlib/iterator.hpp"));
}
