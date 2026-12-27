// Реестр встроенных рефлекторов (`_name_`): единый x-macro-источник и его проекции.
#include "types/reflect.hpp"

#include <gtest/gtest.h>

#include <set>
#include <string>

namespace trust {
namespace {

// Имя и reserved-форма — равноправные записи одного рефлектора (единый вход распознавания).
TEST(ReflectRegistryTest, BothNameFormsResolve) {
    const auto surface = reflect::reflectIdOf("name_of");
    const auto reserved = reflect::reflectIdOf("_name_of_");
    ASSERT_TRUE(surface.has_value());
    ASSERT_TRUE(reserved.has_value());
    EXPECT_EQ(*surface, *reserved);
    EXPECT_EQ(*surface, reflect::ReflectId::NameOf);
}

// Reserved-форма — производная проекция поверхностного имени (обратимая).
TEST(ReflectRegistryTest, ReservedFormRoundTrips) {
    EXPECT_EQ(reflect::reflectReservedName("member_of"), "_member_of_");
    EXPECT_EQ(reflect::reflectReservedFormOf("member_of"), "_member_of_");
    EXPECT_EQ(reflect::reflectReservedFormOf("_member_of_"), "_member_of_");
    EXPECT_EQ(reflect::reflectSurfaceName("_member_of_"), "member_of");
}

// Арность — ОДНА точка по виду аргумента (не частный случай в expander).
TEST(ReflectRegistryTest, ArityByArgKind) {
    EXPECT_EQ(reflect::reflectArity(reflect::ReflectId::NameOf), 1u);
    EXPECT_EQ(reflect::reflectArity(reflect::ReflectId::MemberOf), 2u);
    EXPECT_EQ(reflect::reflectArity(reflect::ReflectId::Annotation), 2u);
}

// Неизвестное имя — без id; близкое по написанию — с подсказкой.
TEST(ReflectRegistryTest, UnknownAndClosestHint) {
    EXPECT_FALSE(reflect::reflectIdOf("_name_off_").has_value());
    EXPECT_EQ(reflect::closestReflectName("_name_off_"), "name_of");
    EXPECT_TRUE(reflect::closestReflectName("zzzzzzzz").empty());
}

// Полнота: список для LSP/справки совпадает с таблицей реестра (единый источник, [fact.owner]).
TEST(ReflectRegistryTest, BuiltinNamesMatchRegistry) {
    const std::vector<std::string> names = reflect::reflectBuiltinNames();
    EXPECT_EQ(names.size(), reflect::kReflectBuiltinCount);
    const std::set<std::string> unique(names.begin(), names.end());
    EXPECT_EQ(unique.size(), names.size()); // имена уникальны
    EXPECT_TRUE(unique.count("is_record") == 1);
    EXPECT_TRUE(unique.count("member_of") == 1);
}

} // namespace
} // namespace trust
