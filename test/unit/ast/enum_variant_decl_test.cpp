// test/unit/ast/enum_variant_decl_test.cpp
// Классификатор объявления sum-типа: постфикс `(...):Enum/:Variant` — объявление; префикс — type-call.
#include "ast/enum_variant_decl.hpp"

#include "gtest/gtest.h"

#include <memory>
#include <string>

namespace trust {
namespace {

std::shared_ptr<DictLiteralNode> makeDict(const char* annotation, bool prefix) {
    auto dict = std::make_shared<DictLiteralNode>(ParserToken::Kind::DictLiteral);
    if (annotation != nullptr) {
        dict->m_type = std::make_shared<IdentType>(std::string(annotation));
    }
    dict->prefix = prefix;
    return dict;
}

TEST(EnumVariantDeclKindTest, PostfixEnumAndVariantAreDeclarations) {
    EXPECT_EQ(enumVariantDeclKindOf(*makeDict("Enum", false)), EnumVariantDeclKind::Enum);
    EXPECT_EQ(enumVariantDeclKindOf(*makeDict("Variant", false)), EnumVariantDeclKind::Variant);
}

TEST(EnumVariantDeclKindTest, PrefixIsTypeCallNotDeclaration) {
    EXPECT_EQ(enumVariantDeclKindOf(*makeDict("Enum", true)), EnumVariantDeclKind::None);
    EXPECT_EQ(enumVariantDeclKindOf(*makeDict("Variant", true)), EnumVariantDeclKind::None);
}

TEST(EnumVariantDeclKindTest, NonSumAnnotationAndNoAnnotationAreNone) {
    EXPECT_EQ(enumVariantDeclKindOf(*makeDict("Int32", false)), EnumVariantDeclKind::None);
    EXPECT_EQ(enumVariantDeclKindOf(*makeDict(nullptr, false)), EnumVariantDeclKind::None);
}

} // namespace
} // namespace trust