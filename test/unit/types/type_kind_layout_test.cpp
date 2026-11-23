// test/unit/types/type_kind_layout_test.cpp
// E14: TypeKind — единое определение идентичности/классификации типа
// в заголовке контракта представления
// (runtime/trust/type_state.hpp через types/typekind.hpp). Проверяется контракт битовой упаковки
// (Group/Data/RefType/TypeClass/SizeUnit) — единственная точка, читающая ось TypeClass.
#include "types/typekind.hpp"

#include <gtest/gtest.h>

namespace trust {
namespace {

TEST(TypeKindLayout, RoundTripsGroupDataRefClassSize) {
    const TypeKind k = makeTypeKind(Group::kIntegers, 32, TypeClass::kNonTrivial, RefType::kShared, SizeUnit::kBits);
    EXPECT_EQ(typeGroupOf(k), Group::kIntegers);
    EXPECT_EQ(typeDataOf(k), 32);
    EXPECT_EQ(typeClassOf(k), TypeClass::kNonTrivial);
    EXPECT_EQ(typeRefOf(k), RefType::kShared);
    EXPECT_EQ(typeSizeUnitOf(k), SizeUnit::kBits);
    EXPECT_TRUE(isBuiltinConcrete(k));

    // Оси независимы: смена RefType не трогает Group/Data/TypeClass.
    const TypeKind r = withRefType(k, RefType::kValue);
    EXPECT_EQ(typeGroupOf(r), Group::kIntegers);
    EXPECT_EQ(typeDataOf(r), 32);
    EXPECT_EQ(typeClassOf(r), TypeClass::kNonTrivial);
    EXPECT_EQ(typeRefOf(r), RefType::kValue);
}

TEST(TypeKindLayout, BuiltinKindCanonicalEncoding) {
    const TypeKind int8 = makeBuiltinTypeKind(Group::kIntegers, 8, TypeClass::kTrivial);
    EXPECT_EQ(typeGroupOf(int8), Group::kIntegers);
    EXPECT_EQ(typeDataOf(int8), 8);
    EXPECT_EQ(typeClassOf(int8), TypeClass::kTrivial);
    EXPECT_TRUE(isBuiltinConcrete(int8));
    EXPECT_TRUE((int8 & kTypeKindBuiltinFlagMask) != 0);

    // Строки: Data — код семейства, TypeClass — NonTrivial (не Trivial).
    EXPECT_EQ(typeDataOf(kStrCharTypeKind), kStringFamilyChar);
    EXPECT_EQ(typeClassOf(kStrCharTypeKind), TypeClass::kNonTrivial);
    EXPECT_TRUE((kStrCharTypeKind & kTypeKindBuiltinFlagMask) != 0);
}

} // namespace
} // namespace trust
