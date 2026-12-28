// Test file: trust::any_to (typed conversion from a dict element Any by kind).
#include "trust/any_convert.hpp"
#include "trust/unicode.hpp"
#include <cstdint>
#include <gtest/gtest.h>
#include <stdexcept>
#include <string>

using trust::Any;
using trust::any_to;
using trust::Rational;

namespace {

// TypeKind: Group(0-7) | Data/размерность(8-15) - кодировка (ABI) trust::Any.
// Any хранит QualType; встроенные типы строятся как TypeId::fromKind (index = 0).
constexpr trust::QualType kInt8 = trust::QualType::fromTypeId(trust::TypeId::fromKind(trust::makeGroupTypeKind(trust::Group::kIntegers, 8u)));
constexpr trust::QualType kInt32 = trust::QualType::fromTypeId(trust::TypeId::fromKind(trust::makeGroupTypeKind(trust::Group::kIntegers, 32u)));
constexpr trust::QualType kInt64 = trust::QualType::fromTypeId(trust::TypeId::fromKind(trust::makeGroupTypeKind(trust::Group::kIntegers, 64u)));
constexpr trust::QualType kFloat64 = trust::QualType::fromTypeId(trust::TypeId::fromKind(trust::makeGroupTypeKind(trust::Group::kNumbers, 64u)));
constexpr trust::QualType kBool = trust::QualType::fromTypeId(trust::TypeId::fromKind(trust::makeGroupTypeKind(trust::Group::kLogical, 1u)));
// Строковый тег — канонический builtin-kind (BuiltinFlag + TypeClass), как у кодогена.
constexpr trust::QualType stringFamilyTag(std::uint8_t family) {
    return trust::QualType::fromTypeId(trust::TypeId::fromKind(trust::makeBuiltinTypeKind(trust::Group::kStrings, family, trust::TypeClass::kNonTrivial)));
}
constexpr trust::QualType kStrCharTag = stringFamilyTag(trust::kStringFamilyChar);

TEST(AnyConvertTest, NumericTarget) {
    EXPECT_EQ(any_to<int32_t>(Any{kInt8, int8_t(42)}), 42);
    EXPECT_EQ(any_to<int64_t>(Any{kInt64, int64_t(100)}), 100);
    EXPECT_DOUBLE_EQ(any_to<double>(Any{kFloat64, 2.5}), 2.5);
    EXPECT_EQ(any_to<int>(Any{kBool, true}), 1); // bool → 1
}

TEST(AnyConvertTest, StringTarget) {
    EXPECT_EQ(any_to<std::string>(Any{kStrCharTag, std::string("hi")}), "hi");
}

TEST(AnyConvertTest, NumericFromStringThrows) {
    EXPECT_THROW(any_to<int32_t>(Any{kStrCharTag, std::string("abc")}), std::runtime_error);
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

TEST(AnyConvertTest, UtfStringFamilies) {
    constexpr trust::QualType kStrChar8Tag = stringFamilyTag(trust::kStringFamilyChar8);
    constexpr trust::QualType kStrChar16Tag = stringFamilyTag(trust::kStringFamilyChar16);
    constexpr trust::QualType kStrChar32Tag = stringFamilyTag(trust::kStringFamilyChar32);

    // Хранение: значение обобщается по семейству (быстрая ветка variant), доступ — через кодек.
    EXPECT_EQ(any_to<std::string>(Any{kStrChar8Tag, std::u8string(u8"ёж 😀")}), "ёж 😀");
    EXPECT_EQ(any_to<std::string>(Any{kStrChar16Tag, std::u16string(u"ёж 😀")}), "ёж 😀");
    EXPECT_EQ(any_to<std::string>(Any{kStrChar32Tag, std::u32string(U"ёж 😀")}), "ёж 😀");

    const std::u8string u8 = any_to<std::u8string>(Any{kStrChar8Tag, std::u8string(u8"ёж")});
    EXPECT_EQ(trust::unicode::toNarrow(std::u8string_view(u8)), "ёж");
    const std::u16string u16 = any_to<std::u16string>(Any{kStrChar16Tag, std::u16string(u"ёж")});
    EXPECT_EQ(trust::unicode::toNarrow(std::u16string_view(u16)), "ёж");
    const std::u32string u32 = any_to<std::u32string>(Any{kStrChar32Tag, std::u32string(U"ёж")});
    EXPECT_EQ(trust::unicode::toNarrow(std::u32string_view(u32)), "ёж");
    // Извлечение в wide и кросс-семейный переход (u16 → UTF-8).
    EXPECT_EQ(any_to<std::wstring>(Any{kStrChar16Tag, std::u16string(u"ёж")}), std::wstring(L"ёж"));
    EXPECT_EQ(any_to<std::string>(Any{kStrChar16Tag, std::u16string(u"😀")}), "😀");
    // Типизированный доступ по C++-типу (getAs) — та же обобщённая ветка.
    const std::u16string viaGetAs = Any{kStrChar16Tag, std::u16string(u"ёж")}.getAs<std::u16string>();
    EXPECT_EQ(trust::unicode::toNarrow(std::u16string_view(viaGetAs)), "ёж");
}

TEST(AnyConvertTest, TCharFamilyStoredByProjection) {
    // TChar-строка — одна trust-идентичность (Data=6); C++-проекция выбирается программой, поэтому
    // носитель принимает любую из трёх базовых строк и перекодирует текст единым кодеком.
    constexpr trust::QualType kStrTCharTag = stringFamilyTag(trust::kStringFamilyTChar);
    EXPECT_EQ(any_to<std::string>(Any{kStrTCharTag, std::wstring(L"ёж")}), "ёж");
    EXPECT_EQ(any_to<std::string>(Any{kStrTCharTag, std::u16string(u"ёж")}), "ёж");
    EXPECT_EQ(any_to<std::string>(Any{kStrTCharTag, std::u32string(U"ёж")}), "ёж");
    EXPECT_EQ(trust::detail::anyToString(Any{kStrTCharTag, std::u16string(u"😀")}), "😀");
}

TEST(AnyConvertTest, NoSilentFallbackForValuelessValue) {
    // Непредставимое значение (пустой носитель) — ошибка контракта, а не тихие 0/0.0/"".
    const Any empty{};
    EXPECT_THROW((void)trust::detail::typedToInt64(empty), std::runtime_error);
    EXPECT_THROW((void)trust::detail::typedToDouble(empty), std::runtime_error);
    EXPECT_THROW((void)trust::detail::typedToStr(empty), std::runtime_error);
    EXPECT_THROW((void)trust::detail::typedValueToString(empty), std::runtime_error);
}

} // namespace
