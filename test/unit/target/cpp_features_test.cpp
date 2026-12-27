// Каталог конструкций генерируемого C++ → минимальный стандарт (`target/cpp_features.hpp`): единственный
// владелец связи «конструкция → уровень» ([fact.owner]/[target.facts-owner]); проверку слоя делает семантика (`[codegen.not-validator]`).
// Проверяем соответствие объявленных уровней (регрессия на ошибочную правку каталога).
#include <gtest/gtest.h>

#include "target/cpp_features.hpp"
#include "target/cpp_standard.hpp"

using namespace trust;

TEST(CppFeatures, MinStandardByFeature) {
    EXPECT_EQ(cppFeatureMinStandard(CppFeature::StdAttrDeprecated), CppStandard::Cpp14);
    EXPECT_EQ(cppFeatureMinStandard(CppFeature::IfConstexpr), CppStandard::Cpp17);
    EXPECT_EQ(cppFeatureMinStandard(CppFeature::StdAttrNodiscard), CppStandard::Cpp17);
    EXPECT_EQ(cppFeatureMinStandard(CppFeature::StdAttrMaybeUnused), CppStandard::Cpp17);
    EXPECT_EQ(cppFeatureMinStandard(CppFeature::TypeTraitsVariableTemplate), CppStandard::Cpp17);
    EXPECT_EQ(cppFeatureMinStandard(CppFeature::StdFormat), CppStandard::Cpp20);
    EXPECT_EQ(cppFeatureMinStandard(CppFeature::Consteval), CppStandard::Cpp20);
    EXPECT_EQ(cppFeatureMinStandard(CppFeature::Constinit), CppStandard::Cpp20);
    EXPECT_EQ(cppFeatureMinStandard(CppFeature::BranchHintAttr), CppStandard::Cpp20);
    EXPECT_EQ(cppFeatureMinStandard(CppFeature::NoUniqueAddress), CppStandard::Cpp20);
    EXPECT_EQ(cppFeatureMinStandard(CppFeature::RequiresClause), CppStandard::Cpp20);
    EXPECT_EQ(cppFeatureMinStandard(CppFeature::Coroutines), CppStandard::Cpp20);
    EXPECT_EQ(cppFeatureMinStandard(CppFeature::IfConsteval), CppStandard::Cpp23);
}

TEST(CppFeatures, Names) {
    EXPECT_EQ(cppFeatureName(CppFeature::IfConstexpr), "IfConstexpr");
    EXPECT_EQ(cppFeatureName(CppFeature::Consteval), "Consteval");
    EXPECT_EQ(cppFeatureName(CppFeature::RequiresClause), "RequiresClause");
    EXPECT_EQ(cppFeatureName(CppFeature::IfConsteval), "IfConsteval");
}