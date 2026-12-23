// Целевой стандарт C++ — единый владелец уровней `target/cpp_standard.hpp`. Проверяем разбор
// написаний, сравнение уровней и связь с целевым контрактом ([target.facts-owner]).
#include <gtest/gtest.h>

#include "target/cpp_standard.hpp"
#include "target/target.hpp"
#include "pipeline/run/target_options.hpp"
#include "driver/options.hpp"

#include <string>

using namespace trust;

TEST(CppStandardParse, CanonicalSpellings) {
    EXPECT_EQ(parseCppStandard("c++11"), CppStandard::Cpp11);
    EXPECT_EQ(parseCppStandard("c++14"), CppStandard::Cpp14);
    EXPECT_EQ(parseCppStandard("c++17"), CppStandard::Cpp17);
    EXPECT_EQ(parseCppStandard("c++20"), CppStandard::Cpp20);
    EXPECT_EQ(parseCppStandard("c++23"), CppStandard::Cpp23);
    EXPECT_EQ(parseCppStandard("c++26"), CppStandard::Cpp26);
}

TEST(CppStandardParse, UnknownIsNullopt) {
    // Нет выдуманного уровня: неизвестное написание -> nullopt (fail-closed).
    EXPECT_FALSE(parseCppStandard("c++29").has_value());
    EXPECT_FALSE(parseCppStandard("gnu++17").has_value());
    EXPECT_FALSE(parseCppStandard("").has_value());
}

TEST(CppStandardParse, SpellingRoundTrips) {
    EXPECT_EQ(cppStandardSpelling(CppStandard::Cpp23), "c++23");
    const auto level = parseCppStandard(cppStandardSpelling(CppStandard::Cpp17));
    ASSERT_TRUE(level.has_value());
    EXPECT_EQ(*level, CppStandard::Cpp17);
}

TEST(CppStandardOrder, AtLeastIsOrderingByLevel) {
    EXPECT_TRUE(cppStandardAtLeast(CppStandard::Cpp23, CppStandard::Cpp17));
    EXPECT_TRUE(cppStandardAtLeast(CppStandard::Cpp17, CppStandard::Cpp17));
    EXPECT_FALSE(cppStandardAtLeast(CppStandard::Cpp17, CppStandard::Cpp23));
    EXPECT_FALSE(cppStandardAtLeast(CppStandard::Cpp20, CppStandard::Cpp23));
}

TEST(CppStandardContract, DefaultIsCpp23) {
    const TargetContract contract;
    EXPECT_EQ(contract.targetInfo().cpp_standard, std::string(kDefaultCppStandard));
    EXPECT_EQ(contract.cppStandardLevel(), CppStandard::Cpp23);
    EXPECT_TRUE(contract.supportsCppStandard(CppStandard::Cpp23));
    EXPECT_FALSE(contract.supportsCppStandard(CppStandard::Cpp26));
}

TEST(CppStandardContract, FollowsNeutralOption) {
    PipelineOpts opts;
    opts.cpp_standard = "c++17";
    const TargetContract contract(targetInfoFromOptions(opts));
    EXPECT_EQ(contract.targetInfo().cpp_standard, "c++17");
    EXPECT_TRUE(contract.supportsCppStandard(CppStandard::Cpp17));
    EXPECT_FALSE(contract.supportsCppStandard(CppStandard::Cpp20));
}
