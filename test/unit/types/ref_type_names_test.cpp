// test/unit/types/ref_type_names_test.cpp
// Единый источник C++-имени/отображаемого имени вида ссылки (types/type/ref_type.hpp):
// полный перечень видов без дублирования switch у потребителей. C++-имя шаблона-обёртки —
// целевой факт (`target`), передаётся вызывающим.

#include "types/type/ref_type.hpp"
#include "types/typekind.hpp"

#include "gtest/gtest.h"

#include <string>

namespace trust {
namespace {

TEST(RefTypeNamesTest, CppNamePerKind) {
    EXPECT_EQ(refTypeCppName(RefType::kPtr, "int32_t"), "int32_t*");
    // `T**` = композиция `ptr<ptr<T>>`: внешний указатель применяется к уже готовому `int32_t*`.
    EXPECT_EQ(refTypeCppName(RefType::kPtr, "int32_t*"), "int32_t**");
    EXPECT_EQ(refTypeCppName(RefType::kRef, "int32_t"), "int32_t&");
    EXPECT_EQ(refTypeCppName(RefType::kRref, "int32_t"), "int32_t&&");
    EXPECT_EQ(refTypeCppName(RefType::kShared, "int32_t", "std::shared_ptr"), "std::shared_ptr<int32_t>");
    EXPECT_EQ(refTypeCppName(RefType::kWeak, "int32_t", "std::weak_ptr"), "std::weak_ptr<int32_t>");
    EXPECT_EQ(refTypeCppName(RefType::kUnique, "int32_t", "std::unique_ptr"), "std::unique_ptr<int32_t>");
    EXPECT_EQ(refTypeCppName(RefType::kUnique, "int32_t", "std::unique_ptr", "D"), "std::unique_ptr<int32_t, D>");
    // mptr не комбинируется с ref-обёртками: возвращается база.
    EXPECT_EQ(refTypeCppName(RefType::kMptr, "int32_t"), "int32_t");
}

TEST(RefTypeNamesTest, EveryKindHasNames) {
#define REF_TYPE_NAMES_CHECK(kind, name, value)                                       \
    do {                                                                              \
        const RefType k = RefType::kind;                                              \
        EXPECT_FALSE(refTypeCppName(k, "T", "Tmpl", "D").empty()) << refTypeName(k);  \
        EXPECT_FALSE(refTypeDisplayName(k, "T", "D", "C").empty()) << refTypeName(k); \
    } while (0);
    TRUST_REF_TYPE_TYPES(REF_TYPE_NAMES_CHECK)
#undef REF_TYPE_NAMES_CHECK
}

TEST(RefTypeNamesTest, DisplayNameMptrNeedsClassPart) {
    EXPECT_EQ(refTypeDisplayName(RefType::kShared, "Int32"), "shared<Int32>");
    EXPECT_EQ(refTypeDisplayName(RefType::kUnique, "Int32", "D"), "unique<Int32, D>");
    EXPECT_EQ(refTypeDisplayName(RefType::kMptr, "Int32", {}, "C"), "Int32 C::*");
}

} // namespace
} // namespace trust
