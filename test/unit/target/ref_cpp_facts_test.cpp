// test/unit/target/ref_cpp_facts_test.cpp
// Целевые C++-факты вида ссылки (target/type_cpp_facts.hpp): C++-имя шаблона-обёртки и include
// (в языковой модели строк C++-имён нет — [target.facts-owner]).

#include "target/type_cpp_facts.hpp"
#include "types/typekind.hpp"

#include "gtest/gtest.h"

#include <algorithm>
#include <string>
#include <vector>

namespace trust {
namespace {

TypeCppFacts seededRefFacts() {
    TypeCppFacts facts;
    seedBuiltinRefCppFacts(facts);
    return facts;
}

TEST(RefCppFactsTest, SeedCoversWrapperKinds) {
    const TypeCppFacts facts = seededRefFacts();
    EXPECT_EQ(facts.refCppTemplateOf(RefType::kShared), "std::shared_ptr");
    EXPECT_EQ(facts.refCppTemplateOf(RefType::kWeak), "std::weak_ptr");
    EXPECT_EQ(facts.refCppTemplateOf(RefType::kUnique), "std::unique_ptr");
    // Охранник (`trust::Locker<T>`) — библиотечный тип, а не вид ссылки: seed его не содержит.
    EXPECT_TRUE(facts.refCppTemplateOf(RefType::kPtr).empty());
}

TEST(RefCppFactsTest, IncludesPerKindAndSync) {
    const TypeCppFacts facts = seededRefFacts();
    const auto has = [](const std::vector<std::string>& v, const std::string& value) { return std::find(v.begin(), v.end(), value) != v.end(); };
    for (const RefType kind : {RefType::kShared, RefType::kWeak, RefType::kUnique}) {
        const auto base = facts.refIncludesOf(kind, false);
        EXPECT_TRUE(has(base, "#include <memory>")) << refTypeName(kind);
        EXPECT_TRUE(has(base, "@stdlib/trusted-cpp.hpp")) << refTypeName(kind);
        EXPECT_FALSE(has(base, "@stdlib/trusted-cpp-sync.hpp")) << refTypeName(kind);
        EXPECT_TRUE(has(facts.refIncludesOf(kind, true), "@stdlib/trusted-cpp-sync.hpp")) << refTypeName(kind);
    }
    EXPECT_TRUE(facts.refIncludesOf(RefType::kPtr, false).empty());
}

TEST(RefCppFactsTest, EveryKindHasExplicitSeedContract) {
    const TypeCppFacts facts = seededRefFacts();
    for (const RefType kind : {RefType::kShared, RefType::kWeak, RefType::kUnique}) {
        EXPECT_FALSE(facts.refCppTemplateOf(kind).empty()) << refTypeName(kind);
    }
    for (const RefType kind : {RefType::kPtr, RefType::kMptr, RefType::kRef, RefType::kRref}) {
        EXPECT_TRUE(facts.refCppTemplateOf(kind).empty()) << refTypeName(kind);
        EXPECT_TRUE(facts.refIncludesOf(kind, false).empty()) << refTypeName(kind);
    }
}

} // namespace
} // namespace trust
