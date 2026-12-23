// test/unit/types/type_kind_layout_test.cpp
// [runtime.single-type-identity]: TypeKind — единое определение идентичности/классификации типа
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

    // Оси независимы: снятие RefType не трогает Group/Data/TypeClass.
    const TypeKind r = withRefType(k, std::nullopt);
    EXPECT_EQ(typeGroupOf(r), Group::kIntegers);
    EXPECT_EQ(typeDataOf(r), 32);
    EXPECT_EQ(typeClassOf(r), TypeClass::kNonTrivial);
    EXPECT_FALSE(typeRefOf(r).has_value());
}

TEST(TypeKindLayout, InvalidRefTypeCodeFaultsClosed) {
    // Коды вида ссылки вне перечисления (удалённые 8..9 и зарезервированные 10..15) —
    // внутренняя ошибка представления (fail-closed), а не тихий вид.
    const TypeKind base = makeTypeKind(Group::kIntegers, 32);
    const TypeKind corrupt = static_cast<TypeKind>((static_cast<std::uint32_t>(base) & ~kTypeKindRefTypeMask) | (8u << kTypeKindRefTypeShift));
    EXPECT_DEATH((void)typeRefOf(corrupt), "invalid RefType code");
    const TypeKind reserved = static_cast<TypeKind>((static_cast<std::uint32_t>(base) & ~kTypeKindRefTypeMask) | (15u << kTypeKindRefTypeShift));
    EXPECT_DEATH((void)typeRefOf(reserved), "invalid RefType code");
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
