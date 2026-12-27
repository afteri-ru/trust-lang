// test/unit/target/cpp_name_test.cpp
// Целевой кодек C++-имени оператора ([target.facts-owner]/[fact.canonicalizer]): написание `operator<sym>`; формата суффиксов
// перегрузок здесь НЕТ (C++-имена различает C++-ABI).
#include "target/target.hpp"
#include "target/cpp_name_codec.hpp"

#include <string>
#include <vector>
#include <gtest/gtest.h>

namespace trust {
namespace {

TEST(CppNameTest, OperatorSpellingIsTargetCodec) {
    EXPECT_EQ(TargetContract::cppOperatorName("=="), "operator==");
    EXPECT_EQ(TargetContract::cppOperatorName("[]"), "operator[]");
    EXPECT_EQ(TargetContract::cppOperatorName("()"), "operator()");
    EXPECT_EQ(TargetContract::cppOperatorName("*"), "operator*");
}

// C++-примитив проверяемой арифметики — целевой кодек ([target.facts-owner]); имена генерируются из ЕДИНОГО
// X-macro `TRUST_ARITH_OVERFLOW_BUILTINS` (значения enum и написание — один источник).
TEST(CppNameTest, OverflowBuiltinIsTargetCodec) {
    EXPECT_EQ(TargetContract::cppOverflowBuiltin(ArithOverflowOp::kAdd), "__builtin_add_overflow");
    EXPECT_EQ(TargetContract::cppOverflowBuiltin(ArithOverflowOp::kSub), "__builtin_sub_overflow");
    EXPECT_EQ(TargetContract::cppOverflowBuiltin(ArithOverflowOp::kMul), "__builtin_mul_overflow");
}

// Целевой кодек scope-пути: extension-namespace-сегмент получает `$` (инъективно: `I$` ≠ `I_ns`,
// `$` не появляется в `encodeIdent` и не совпадает с внутренними `$<enc>`/`$$<enc>`); class-scope
// (вложенный тип) не манплится.
TEST(CppNameTest, ScopePathExtensionNamespaceAndTypeScope) {
    const auto isExtension = [](std::string_view prefix, std::string_view segment) { return prefix.empty() && segment == "I"; };
    EXPECT_EQ(cppNamespacePath("I", isExtension), "I$");
    EXPECT_EQ(cppNamespacePath("I::sub", isExtension), "I$::sub");
    EXPECT_EQ(cppNamespacePath("I_ns", isExtension), "I_ns");
    EXPECT_EQ(cppNamespacePath("::I::", isExtension), "I$");

    const std::vector<CppScopeSegmentRole> typeScope = {CppScopeSegmentRole::kNamespace, CppScopeSegmentRole::kTypeScope};
    EXPECT_EQ(cppTypedScopePath("ns::Box", typeScope, [](std::string_view, std::string_view segment) { return segment == "Box"; }), "ns::Box");
    const std::vector<CppScopeSegmentRole> extNs = {CppScopeSegmentRole::kNamespace};
    EXPECT_EQ(cppTypedScopePath("I", extNs, isExtension), "I$");
}

} // namespace
} // namespace trust