// test/unit/target/cpp_name_test.cpp
// Целевой кодек C++-имени оператора (R37/R5): написание `operator<sym>`; формата суффиксов
// перегрузок здесь НЕТ (C++-имена различает C++-ABI).
#include "target/target.hpp"

#include <gtest/gtest.h>

namespace trust {
namespace {

TEST(CppNameTest, OperatorSpellingIsTargetCodec) {
    EXPECT_EQ(TargetContract::cppOperatorName("=="), "operator==");
    EXPECT_EQ(TargetContract::cppOperatorName("[]"), "operator[]");
    EXPECT_EQ(TargetContract::cppOperatorName("()"), "operator()");
    EXPECT_EQ(TargetContract::cppOperatorName("*"), "operator*");
}

} // namespace
} // namespace trust