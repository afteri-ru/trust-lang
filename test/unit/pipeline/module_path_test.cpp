// module_path_test.cpp - unit tests for ModulePath (единственный парсер/сборщик spelling пути)
#include "location/module_path.hpp"

#include <gtest/gtest.h>
#include <string>
#include <utility>
#include <vector>

namespace trust {
namespace {

TEST(ModulePathTest, ParsesAllPrefixKinds) {
    const auto file = ModulePath::parse("\\a");
    ASSERT_TRUE(file.has_value());
    EXPECT_EQ(file->kind, ModulePath::Kind::File);
    EXPECT_EQ(file->components, (std::vector<std::string>{"a"}));
    EXPECT_TRUE(file->package.empty());
    EXPECT_EQ(file->prefixLength(), 1u);

    const auto module = ModulePath::parse("\\\\module");
    ASSERT_TRUE(module.has_value());
    EXPECT_EQ(module->kind, ModulePath::Kind::Module);
    EXPECT_EQ(module->components, (std::vector<std::string>{"module"}));
    EXPECT_EQ(module->prefixLength(), 2u);

    const auto nested = ModulePath::parse("\\\\dir\\a");
    ASSERT_TRUE(nested.has_value());
    EXPECT_EQ(nested->kind, ModulePath::Kind::Module);
    EXPECT_EQ(nested->components, (std::vector<std::string>{"dir", "a"}));
    EXPECT_EQ(nested->relative(), "dir/a");

    const auto package = ModulePath::parse("\\\\\\pkg\\dir\\a");
    ASSERT_TRUE(package.has_value());
    EXPECT_EQ(package->kind, ModulePath::Kind::Package);
    EXPECT_EQ(package->package, "pkg");
    EXPECT_EQ(package->components, (std::vector<std::string>{"dir", "a"}));
    EXPECT_EQ(package->relative(), "dir/a");

    const auto whole_package = ModulePath::parse("\\\\\\pkg");
    ASSERT_TRUE(whole_package.has_value());
    EXPECT_EQ(whole_package->kind, ModulePath::Kind::Package);
    EXPECT_EQ(whole_package->package, "pkg");
    EXPECT_TRUE(whole_package->components.empty());
}

TEST(ModulePathTest, RejectsMalformedSpellings) {
    for (const std::string& spelling : {"a", "", R"(\)", R"(\\)", R"(\\\)", R"(\\\\)", R"(\a\)", R"(\\a\\b)", R"(\\\a\\b)", R"(\\\a\)"}) {
        EXPECT_FALSE(ModulePath::parse(spelling).has_value()) << "must reject: " << spelling;
    }
}

TEST(ModulePathTest, ToStringRoundTripsParse) {
    for (const std::string& spelling : {"\\\\a", "\\\\module", "\\\\grp\\a", "\\\\\\pkg", "\\\\\\pkg\\grp\\a", "\\\\\\pkg\\a_b"}) {
        const auto parsed = ModulePath::parse(spelling);
        ASSERT_TRUE(parsed.has_value()) << spelling;
        EXPECT_EQ(parsed->toString(), spelling);
    }
}

TEST(ModulePathTest, ComponentsWithUnderscoreStayDistinct) {
    const auto first = ModulePath::parse("\\\\a\\b_c");
    const auto second = ModulePath::parse("\\\\a_b\\c");
    ASSERT_TRUE(first.has_value());
    ASSERT_TRUE(second.has_value());
    EXPECT_NE(first->toString(), second->toString());
    EXPECT_EQ(first->relative(), "a/b_c");
    EXPECT_EQ(second->relative(), "a_b/c");
}

} // namespace
} // namespace trust
