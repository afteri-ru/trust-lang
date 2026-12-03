// Test file: Dict runtime type (universal heterogeneous dictionary with Any).
#include "stdlib/core/builtin/dict.hpp"
#include <complex>
#include <cstdint>
#include <format>
#include <gtest/gtest.h>
#include <stdexcept>
#include <string>
#include <variant>

using trust::Dict;
using trust::Rational;
using trust::Any;

namespace {

// TypeKind: Group(0-7) | Data/размерность(8-15). Значения групп - кодировка (ABI)
// trust::Any; здесь собраны виды, используемые в тестах словаря.
// Any хранит QualType; встроенные типы рантайма строятся как TypeId::fromKind (index = 0).
constexpr trust::QualType kInt8 = trust::QualType::fromTypeId(trust::TypeId::fromKind(trust::makeGroupTypeKind(trust::Group::kIntegers, 8u)));
constexpr trust::QualType kInt32 = trust::QualType::fromTypeId(trust::TypeId::fromKind(trust::makeGroupTypeKind(trust::Group::kIntegers, 32u)));
constexpr trust::QualType kFloat64 = trust::QualType::fromTypeId(trust::TypeId::fromKind(trust::makeGroupTypeKind(trust::Group::kNumbers, 64u)));
constexpr trust::QualType kBool = trust::QualType::fromTypeId(trust::TypeId::fromKind(trust::makeGroupTypeKind(trust::Group::kLogical, 1u)));
constexpr trust::QualType kStrCharTag = trust::QualType::fromTypeId(trust::TypeId::fromKind(trust::makeGroupTypeKind(trust::Group::kStrings, 1u)));
constexpr trust::QualType kDict = trust::QualType::fromTypeId(trust::TypeId::fromKind(trust::makeGroupTypeKind(trust::Group::kDicts, 1u)));
constexpr trust::QualType kRational = trust::QualType::fromTypeId(trust::TypeId::fromKind(trust::makeGroupTypeKind(trust::Group::kArbitraryPrecision, 1u)));
constexpr trust::QualType kBigInteger = trust::QualType::fromTypeId(trust::TypeId::fromKind(trust::makeGroupTypeKind(trust::Group::kArbitraryPrecision, 2u)));
constexpr trust::QualType kComplex64 = trust::QualType::fromTypeId(trust::TypeId::fromKind(trust::makeGroupTypeKind(trust::Group::kComplex, 64u)));

TEST(DictTest, AnyKindDecode) {
    // Декодирование TypeKind методами Any (группа/размерность/предикаты).
    const Any tvInt8{kInt8, int8_t(1)};
    EXPECT_EQ(tvInt8.group(), trust::Group::kIntegers);
    EXPECT_EQ(tvInt8.data(), 8u);
    EXPECT_TRUE(tvInt8.isInteger());
    EXPECT_TRUE(tvInt8.isNumeric());
    EXPECT_FALSE(tvInt8.isString());

    const Any tvBool{kBool, true};
    EXPECT_TRUE(tvBool.isBool());
    EXPECT_FALSE(tvBool.isNumeric()); // Bool - логическая группа, не арифметическая

    const Any tvStr{kStrCharTag, std::string("x")};
    EXPECT_TRUE(tvStr.isStrChar());
    EXPECT_TRUE(tvStr.isString());

    const Any tvF{kFloat64, 1.0};
    EXPECT_TRUE(tvF.isFloat());
    EXPECT_TRUE(tvF.isNumeric());

    const Any tvDict{kDict, Dict{}};
    EXPECT_TRUE(tvDict.isDict());
}

TEST(DictTest, DefaultCtorEmpty) {
    Dict d;
    EXPECT_TRUE(d.empty());
    EXPECT_EQ(d.size(), 0u);
}

TEST(DictTest, InitializerListConstruction) {
    // (1, two=2, name=3,) - безымянный элемент + именованные.
    Dict d{{"", Any{kInt32, 1}}, {"two", Any{kInt32, 2}}, {"name", Any{kInt32, 3}}};
    EXPECT_EQ(d.size(), 3u);
    EXPECT_FALSE(d.empty());
    EXPECT_TRUE(d.contains("two"));
    EXPECT_TRUE(d.contains("name"));
    EXPECT_EQ(d.index("two"), 1);
    EXPECT_EQ(d.index("missing"), -1);
}

TEST(DictTest, AccessByName) {
    Dict d{{"two", Any{kInt32, 2}}, {"name", Any{kInt32, 3}}};
    EXPECT_EQ(d.at("two").getAs<int>(), 2);
    EXPECT_EQ(d["name"].getAs<int>(), 3);
}

TEST(DictTest, AccessByIndexAndNegativeIndex) {
    Dict d{{"", Any{kInt32, 10}}, {"", Any{kInt32, 20}}, {"", Any{kInt32, 30}}};
    EXPECT_EQ(d.at(0).getAs<int>(), 10);
    EXPECT_EQ(d.at(2).getAs<int>(), 30);
    // Отрицательный индекс - с конца.
    EXPECT_EQ(d.at(-1).getAs<int>(), 30);
    EXPECT_EQ(d.at(-3).getAs<int>(), 10);
}

TEST(DictTest, ThrowsOnBadIndex) {
    Dict d{{"", Any{kInt32, 1}}};
    EXPECT_THROW(d.at(1), trust::OutcomeMinus);
    EXPECT_THROW(d.at(-2), trust::OutcomeMinus);
}

TEST(DictTest, ThrowsOnMissingName) {
    Dict d{{"two", Any{kInt32, 2}}};
    EXPECT_THROW(d.at("nope"), trust::OutcomeMinus);
}

TEST(DictTest, PushBackAndClear) {
    Dict d;
    d.push_back("a", Any{kInt32, 1});
    d.push_back("", Any{kInt32, 2});
    EXPECT_EQ(d.size(), 2u);
    EXPECT_TRUE(d.contains("a"));
    d.clear();
    EXPECT_TRUE(d.empty());
}

TEST(DictTest, GetAsTyped) {
    Dict d{{"int", Any{kInt32, 42}},
           {"dbl", Any{kFloat64, 2.5}},
           {"str", Any{kStrCharTag, std::string("hi")}},
           {"flag", Any{kBool, true}}};
    EXPECT_EQ(d.getAs<int>("int"), 42);
    EXPECT_DOUBLE_EQ(d.getAs<double>("dbl"), 2.5);
    EXPECT_EQ(d.getAs<std::string>("str"), "hi");
    EXPECT_EQ(d.getAs<bool>("flag"), true);
}

TEST(DictTest, GetAsThrowsOnTypeMismatch) {
    Dict d{{"int", Any{kInt32, 42}}};
    EXPECT_THROW(d.getAs<std::string>("int"), std::bad_any_cast);
}

TEST(DictTest, UniversalConverters) {
    Dict d{{"", Any{kInt32, 42}}};
    EXPECT_EQ(d.GetAsInteger(), 42);
    EXPECT_EQ(d.GetAsBoolean(), 1);
    EXPECT_DOUBLE_EQ(d.GetAsNumber(), 42.0);
    Dict s{{"", Any{kStrCharTag, std::string("7")}}};
    EXPECT_EQ(s.GetAsInteger(), 7);
    EXPECT_EQ(s.GetAsString(), "7");
}

TEST(DictTest, UniversalConvertersOnEmptyThrows) {
    Dict d;
    EXPECT_THROW(d.GetAsInteger(), std::runtime_error);
    EXPECT_THROW(d.GetAsString(), std::runtime_error);
}

TEST(DictTest, Equality) {
    Dict a{{"x", Any{kInt32, 1}}};
    Dict b{{"x", Any{kInt32, 1}}};
    Dict c{{"x", Any{kInt32, 2}}};
    EXPECT_TRUE(a == b);
    EXPECT_TRUE(a != c);
}

TEST(DictTest, NestedDict) {
    // Значение - вложенный словарь (гетерогенность); Dict лежит в std::any-ветке Any.
    Dict inner{{"k", Any{kInt32, 5}}};
    Dict outer{{"inner", Any{kDict, inner}}};
    const Dict got = outer.at("inner").getAs<Dict>();
    EXPECT_EQ(got.getAs<int>("k"), 5);
}

TEST(DictTest, RationalInFastBranch) {
    // Rational - быстрая ветка variant ПО ЗНАЧЕНИЮ (не std::any), как числа/bool/строки.
    const Any tv{kRational, Rational("3", "4")};
    EXPECT_TRUE(tv.isRational());
    EXPECT_TRUE(std::holds_alternative<Rational>(tv.storage));
    EXPECT_FALSE(std::holds_alternative<std::any>(tv.storage));
    EXPECT_EQ(tv.getAs<Rational>().GetAsString(), "3\\4");
}

TEST(DictTest, RationalInDictAccess) {
    Dict d{{"half", Any{kRational, Rational("1", "2")}}};
    // Доступ по известному типу - напрямую из быстрой ветки (getAs<Rational>).
    const Rational got = d.at("half").getAs<Rational>();
    EXPECT_EQ(got.GetAsString(), "1\\2");
    EXPECT_TRUE(std::holds_alternative<Rational>(d.at("half").storage));
}

TEST(DictTest, RationalDictCopyAndEqual) {
    // Копирование Dict с Rational - по значению (внутренний deep-copy Rational, без разделения).
    Dict a{{"r", Any{kRational, Rational("1", "2")}}};
    Dict b = a;
    Dict c{{"r", Any{kRational, Rational("3", "4")}}};
    EXPECT_EQ(a.at("r").getAs<Rational>().GetAsString(), "1\\2");
    EXPECT_EQ(b.at("r").getAs<Rational>().GetAsString(), "1\\2");
    EXPECT_TRUE(a == b); // равные значения → равны
    EXPECT_TRUE(a != c); // разные значения → не равны
}

TEST(DictTest, RationalUniversalConverters) {
    Dict d{{"", Any{kRational, Rational("7", "1")}}};
    EXPECT_EQ(d.GetAsInteger(), 7);
    EXPECT_DOUBLE_EQ(d.GetAsNumber(), 7.0);
    EXPECT_EQ(d.GetAsBoolean(), 1);
    EXPECT_EQ(d.GetAsString(), "7\\1");
}

TEST(DictTest, RationalDictPrint) {
    Dict d{{"half", Any{kRational, Rational("1", "2")}}};
    EXPECT_EQ(std::format("{}", d), "(half=1\\2,)");
}

TEST(DictTest, Truthiness) {
    Dict empty;
    EXPECT_FALSE(static_cast<bool>(empty));
    Dict d{{"", Any{kInt32, 5}}};
    EXPECT_TRUE(static_cast<bool>(d));
}

TEST(DictTest, PopFront) {
    Dict d{{"", Any{kInt32, 1}}, {"", Any{kInt32, 2}}, {"", Any{kInt32, 3}}};
    EXPECT_EQ(d.size(), 3u);
    auto first = d.pop_front();
    EXPECT_EQ(d.size(), 2u);
    // pop_front возвращает НОСИТЕЛЬ: тег типа элемента сохраняется (Int32 хранится как int64_t).
    EXPECT_EQ(first.type.getTypeId(), kInt32.getTypeId());
    EXPECT_EQ(first.getAs<int64_t>(), 1);
    d.pop_front();
    d.pop_front();
    EXPECT_TRUE(d.empty());
    EXPECT_THROW(d.pop_front(), trust::OutcomeMinus);
}

TEST(DictTest, RuntimeStateLayoutMatchesCompilerLayout) {
    // Byte-aligned: registry_index - 24 бита, state-байт - 24..31. Layout общий для компилятора и
    // рантайма (единственный заголовок trust/type_state.hpp), здесь фиксируется значение
    // контракта представления.
    EXPECT_EQ(trust::kTypeIndexMask, 0x00FFFFFFu);
    EXPECT_EQ(trust::kQualifierMask, 0xFF000000ull);
    EXPECT_EQ(trust::kConstFlag, 0x40000000ull);
    EXPECT_EQ(trust::kInferredFlag, 0x80000000ull);

    const trust::TypeId maxIndex = trust::TypeId::fromParts(0u, trust::kMaxTypeIndex);
    EXPECT_EQ(trust::getRegistryIndex(maxIndex), trust::kMaxTypeIndex);
    EXPECT_EQ(trust::getUnqualifiedType(trust::TypeId::fromRaw(maxIndex.raw() | trust::kQualifierMask)), maxIndex);
}

TEST(DictTest, StateFlagsDoNotAffectValueEquality) {
    // Any несёт QualType (identity + квалификаторы), но равенство — по identity:
    // const/inferred не создают новый тип и не влияют на сравнение элементов словаря.
    const trust::QualType plain = kInt32;
    const trust::QualType qualified = plain.withConst().withInferred();

    const Any a{plain, 1};
    const Any b{qualified, 1};
    EXPECT_FALSE(a.type.isConst());
    EXPECT_TRUE(b.type.isConst());
    EXPECT_TRUE(b.type.isInferred());
    EXPECT_EQ(a.type.getTypeId(), b.type.getTypeId());

    const Dict left{{"x", a}};
    const Dict right{{"x", b}};
    EXPECT_TRUE(left == right);

    // Разные identity (Int32 vs Int64) — разные значения, даже при совпадающей полезной нагрузке.
    const Dict other{{"x", Any{trust::QualType::fromTypeId(trust::TypeId::fromKind(trust::makeGroupTypeKind(trust::Group::kIntegers, 64u))), 1}}};
    EXPECT_FALSE(left == other);
}

TEST(DictTest, ToAnyNaturalType) {
    const Any tvBool{kBool, true};
    EXPECT_TRUE(std::any_cast<bool>(tvBool.toAny()));
    const Any tvInt{kInt32, int32_t(42)};
    EXPECT_EQ(std::any_cast<int64_t>(tvInt.toAny()), 42);
    const Any tvStr{kStrCharTag, std::string("abc")};
    EXPECT_EQ(std::any_cast<std::string>(tvStr.toAny()), "abc");
}

TEST(DictTest, ComplexInFastBranch) {
    // Complex - быстрая ветка variant (обобщение в std::complex<double>), НЕ std::any.
    const Any tv{kComplex64, std::complex<double>{1.0, 2.0}};
    EXPECT_TRUE(tv.isComplex());
    EXPECT_FALSE(tv.isNumeric());
    EXPECT_TRUE(std::holds_alternative<std::complex<double>>(tv.storage));
    EXPECT_FALSE(std::holds_alternative<std::any>(tv.storage));
    EXPECT_EQ(tv.getAs<std::complex<double>>(), (std::complex<double>{1.0, 2.0}));
}

TEST(DictTest, BigIntegerInFastBranch) {
    // BigInteger - быстрая ветка variant ПО ЗНАЧЕНИЮ (не std::any); isRational() для него ложно.
    const Any tv{kBigInteger, trust::BigInteger("123456789012345678901234567890")};
    EXPECT_TRUE(tv.isBigInteger());
    EXPECT_FALSE(tv.isRational());
    EXPECT_TRUE(std::holds_alternative<trust::BigInteger>(tv.storage));
    EXPECT_FALSE(std::holds_alternative<std::any>(tv.storage));
    EXPECT_EQ(tv.getAs<trust::BigInteger>().GetAsString(), "123456789012345678901234567890");
}

TEST(DictTest, ComplexBigIntegerDictRoundTrip) {
    Dict d{{"c", Any{kComplex64, std::complex<double>{3.0, -4.0}}}, {"b", Any{kBigInteger, trust::BigInteger("42")}}};
    EXPECT_TRUE(std::holds_alternative<std::complex<double>>(d.at("c").storage));
    EXPECT_TRUE(std::holds_alternative<trust::BigInteger>(d.at("b").storage));
    EXPECT_EQ(d.at("c").getAs<std::complex<double>>(), (std::complex<double>{3.0, -4.0}));
    EXPECT_EQ(d.at("b").getAs<trust::BigInteger>().GetAsString(), "42");
}


} // namespace
