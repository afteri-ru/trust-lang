// Test file: trust::any_to (typed conversion from a dict element Any by kind).
#include "trust/any_convert.hpp"
#include <cstdint>
#include <gtest/gtest.h>
#include <stdexcept>
#include <string>

using trust::any_to;
using trust::Rational;
using trust::Any;

namespace {

// TypeKind: Group(0-7) | Data/размерность(8-15) - кодировка (ABI) trust::Any.
// Any хранит QualType; встроенные типы строятся как TypeId::fromKind (index = 0).
constexpr trust::QualType kInt8 = trust::QualType::fromTypeId(trust::TypeId::fromKind(trust::makeGroupTypeKind(trust::Group::kIntegers, 8u)));
constexpr trust::QualType kInt32 = trust::QualType::fromTypeId(trust::TypeId::fromKind(trust::makeGroupTypeKind(trust::Group::kIntegers, 32u)));
constexpr trust::QualType kInt64 = trust::QualType::fromTypeId(trust::TypeId::fromKind(trust::makeGroupTypeKind(trust::Group::kIntegers, 64u)));
constexpr trust::QualType kFloat64 = trust::QualType::fromTypeId(trust::TypeId::fromKind(trust::makeGroupTypeKind(trust::Group::kNumbers, 64u)));
constexpr trust::QualType kBool = trust::QualType::fromTypeId(trust::TypeId::fromKind(trust::makeGroupTypeKind(trust::Group::kLogical, 1u)));
constexpr trust::QualType kStrChar = trust::QualType::fromTypeId(trust::TypeId::fromKind(trust::makeGroupTypeKind(trust::Group::kStrChar, 1u)));

TEST(AnyConvertTest, NumericTarget) {
    EXPECT_EQ(any_to<int32_t>(Any{kInt8, int8_t(42)}), 42);
    EXPECT_EQ(any_to<int64_t>(Any{kInt64, int64_t(100)}), 100);
    EXPECT_DOUBLE_EQ(any_to<double>(Any{kFloat64, 2.5}), 2.5);
    EXPECT_EQ(any_to<int>(Any{kBool, true}), 1); // bool → 1
}

TEST(AnyConvertTest, StringTarget) {
    EXPECT_EQ(any_to<std::string>(Any{kStrChar, std::string("hi")}), "hi");
}

TEST(AnyConvertTest, NumericFromStringThrows) {
    EXPECT_THROW(any_to<int32_t>(Any{kStrChar, std::string("abc")}), std::runtime_error);
}

TEST(AnyConvertTest, StringFromNumberThrows) {
    EXPECT_THROW(any_to<std::string>(Any{kInt32, int32_t(42)}), std::runtime_error);
}

TEST(AnyConvertTest, RationalTarget) {
    constexpr trust::QualType kRational = trust::QualType::fromTypeId(trust::TypeId::fromKind(trust::makeGroupTypeKind(trust::Group::kArbitraryPrecision, 1u)));
    // Rational - быстрая ветка variant (по значению); any_to<Rational> читает её напрямую.
    const Rational r = any_to<Rational>(Any{kRational, Rational("3", "4")});
    EXPECT_EQ(r.GetAsString(), "3\\4");
    // Числовое приведение из Rational (GetAsNumber).
    EXPECT_DOUBLE_EQ(any_to<double>(Any{kRational, Rational("5", "2")}), 2.5);
}

} // namespace
