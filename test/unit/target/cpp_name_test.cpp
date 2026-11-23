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

// C++-примитив проверяемой арифметики — целевой кодек (R37); имена генерируются из ЕДИНОГО
// X-macro `TRUST_ARITH_OVERFLOW_BUILTINS` (значения enum и написание — один источник).
TEST(CppNameTest, OverflowBuiltinIsTargetCodec) {
    EXPECT_EQ(TargetContract::cppOverflowBuiltin(ArithOverflowOp::kAdd), "__builtin_add_overflow");
    EXPECT_EQ(TargetContract::cppOverflowBuiltin(ArithOverflowOp::kSub), "__builtin_sub_overflow");
    EXPECT_EQ(TargetContract::cppOverflowBuiltin(ArithOverflowOp::kMul), "__builtin_mul_overflow");
}

} // namespace
} // namespace trust