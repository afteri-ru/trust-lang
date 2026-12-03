// test/unit/types/group_test.cpp
// Таксономия Group: один перечень в заголовке контракта представления -> enum;
// категории и трейты —
// исчерпывающие записи на Group (types/group.hpp).
#include "types/group.hpp"

#include "gtest/gtest.h"

#include <cstddef>

namespace trust {
namespace {

constexpr CategoryMask kAllCategoryBits = (1u << static_cast<uint8_t>(ValueCategory::kCount)) - 1u;
constexpr std::size_t kGroupCount = static_cast<std::size_t>(Group::kStrings) + 1;

TEST(GroupTaxonomyTest, CategoryMasksUseOnlyKnownBits) {
    for (std::size_t i = 0; i < kGroupCount; ++i) {
        const Group g = static_cast<Group>(i);
        EXPECT_EQ(categoryMaskOf(g) & ~kAllCategoryBits, 0u) << static_cast<int>(i);
    }
}

TEST(GroupTaxonomyTest, TraitsUseOnlyKnownBits) {
    for (std::size_t i = 0; i < kGroupCount; ++i) {
        const Group g = static_cast<Group>(i);
        EXPECT_EQ(traitsOf(g) & ~static_cast<GroupTraits>(0x0F), 0u) << static_cast<int>(i);
    }
    // Неизвестное (повреждённое) значение группы — нет категории и трейтов, без падения.
    EXPECT_EQ(categoryMaskOf(static_cast<Group>(200)), 0u);
    EXPECT_EQ(traitsOf(static_cast<Group>(200)), static_cast<GroupTraits>(GroupTrait::kNone));
}

TEST(GroupTaxonomyTest, CategoryMembership) {
    EXPECT_TRUE(belongsToCategory(Group::kVoid, ValueCategory::kVoid));
    EXPECT_TRUE(belongsToCategory(Group::kAny, ValueCategory::kAny));
    EXPECT_TRUE(belongsToCategory(Group::kLogical, ValueCategory::kArithmetics));
    EXPECT_TRUE(belongsToCategory(Group::kBFloat, ValueCategory::kArithmetics));
    EXPECT_TRUE(belongsToCategory(Group::kChars, ValueCategory::kStrings));
    EXPECT_TRUE(belongsToCategory(Group::kStrings, ValueCategory::kStrings));
    EXPECT_TRUE(belongsToCategory(Group::kComplex, ValueCategory::kArithmetics));
    EXPECT_TRUE(belongsToCategory(Group::kArbitraryPrecision, ValueCategory::kArithmetics));
    EXPECT_TRUE(belongsToCategory(Group::kDicts, ValueCategory::kContainers));
    EXPECT_TRUE(belongsToCategory(Group::kNativeTemplate, ValueCategory::kContainers));
    EXPECT_TRUE(belongsToCategory(Group::kTensors, ValueCategory::kTensors));
    EXPECT_TRUE(belongsToCategory(Group::kEnums, ValueCategory::kStructured));
    EXPECT_TRUE(belongsToCategory(Group::kVariants, ValueCategory::kStructured));
    EXPECT_TRUE(belongsToCategory(Group::kCallable, ValueCategory::kCallable));
    EXPECT_TRUE(belongsToCategory(Group::kClassDefs, ValueCategory::kClasses));
    EXPECT_TRUE(belongsToCategory(Group::kRanges, ValueCategory::kRanges));
    EXPECT_TRUE(belongsToCategory(Group::kIterators, ValueCategory::kIterators));
    EXPECT_TRUE(belongsToCategory(Group::kDateTime, ValueCategory::kDateTime));
    EXPECT_TRUE(belongsToCategory(Group::kAsync, ValueCategory::kAsync));
    EXPECT_TRUE(belongsToCategory(Group::kAccessPolicy, ValueCategory::kSync));
    EXPECT_TRUE(belongsToCategory(Group::kExceptions, ValueCategory::kExceptions));
    EXPECT_TRUE(belongsToCategory(Group::kDeleterPolicy, ValueCategory::kNative));
    EXPECT_TRUE(belongsToCategory(Group::kEllipsis, ValueCategory::kEllipsis));

    // Не-категорийные группы: ни значения, ни представления.
    EXPECT_EQ(categoryMaskOf(Group::kReftype), 0u);
    EXPECT_EQ(categoryMaskOf(Group::kTypeSets), 0u);
    EXPECT_EQ(categoryMaskOf(Group::kRequirements), 0u);

    EXPECT_FALSE(belongsToCategory(Group::kIntegers, ValueCategory::kStrings));
    // Символы — категория Strings, не числа: символьные семейства не arithmetic.
    EXPECT_FALSE(belongsToCategory(Group::kChars, ValueCategory::kArithmetics));
    EXPECT_FALSE(belongsToCategory(Group::kStrings, ValueCategory::kArithmetics));
    EXPECT_FALSE(belongsToCategory(Group::kStructs, ValueCategory::kClasses));
}

TEST(GroupTaxonomyTest, TraitsAreIndependentBits) {
    constexpr GroupTrait kTraits[] = {GroupTrait::kAbstract, GroupTrait::kMarker, GroupTrait::kClassLike, GroupTrait::kRuntimePolymorphic};
    for (std::size_t i = 0; i < 4; ++i) {
        for (std::size_t j = i + 1; j < 4; ++j) {
            EXPECT_EQ(static_cast<GroupTraits>(kTraits[i]) & static_cast<GroupTraits>(kTraits[j]), 0u);
        }
    }
}

TEST(GroupTaxonomyTest, AbstractGroupsRequireEmptyData) {
    EXPECT_TRUE(isAbstractGroup(Group::kContainers));
    EXPECT_TRUE(isAbstractGroup(Group::kClasses));
    EXPECT_TRUE(isAbstractGroup(Group::kAny));
    EXPECT_FALSE(isAbstractGroup(Group::kIntegers));
    EXPECT_FALSE(isAbstractGroup(Group::kDicts));
    EXPECT_FALSE(isAbstractGroup(Group::kNativeTemplate));
}

TEST(GroupTaxonomyTest, ProviderGateMarkers) {
    EXPECT_TRUE(isMarkerGroup(Group::kAuto));
    EXPECT_TRUE(isMarkerGroup(Group::kVoid));
    EXPECT_TRUE(isMarkerGroup(Group::kEllipsis));
    EXPECT_TRUE(isMarkerGroup(Group::kClasses));
    EXPECT_TRUE(isMarkerGroup(Group::kArithmetics));
    EXPECT_FALSE(isMarkerGroup(Group::kIntegers));
    EXPECT_FALSE(isMarkerGroup(Group::kDicts));
}

TEST(GroupTaxonomyTest, ClassLikeVersusRuntimePolymorphic) {
    // Class-like — вопрос планировщика type-check (включая trust-record'ы).
    EXPECT_TRUE(isClassLikeGroup(Group::kStructs));
    EXPECT_TRUE(isClassLikeGroup(Group::kClassDefs));
    EXPECT_TRUE(isClassLikeGroup(Group::kClasses));
    EXPECT_FALSE(isClassLikeGroup(Group::kIntegers));

    // Runtime-polymorphic — только группы, чей C++-полиморфизм не виден в MethodTable.
    EXPECT_TRUE(isRuntimePolymorphicGroup(Group::kClasses));
    EXPECT_TRUE(isRuntimePolymorphicGroup(Group::kExceptions));
    EXPECT_TRUE(isRuntimePolymorphicGroup(Group::kNativeTemplate));
    EXPECT_FALSE(isRuntimePolymorphicGroup(Group::kStructs));
    EXPECT_FALSE(isRuntimePolymorphicGroup(Group::kClassDefs));
}

} // namespace
} // namespace trust