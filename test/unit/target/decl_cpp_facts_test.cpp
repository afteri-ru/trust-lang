// test/unit/target/decl_cpp_facts_test.cpp
// D1: целевые C++-факты объявления неизменяемы после назначения (повтор — только тем же значением).

#include "target/decl_cpp_facts.hpp"
#include "location/decl_id.hpp"
#include "utils/ice.hpp"

#include "gtest/gtest.h"

#include <string>

namespace trust {
namespace {

TEST(DeclCppFactsTest, AssignedNameIsImmutable) {
    DeclCppFacts facts;
    const DeclId id = DeclId::fromParts(declarationOwnerHash("m"), 1);
    facts.setCppName(id, "N::f");
    EXPECT_EQ(facts.cppNameOf(id), "N::f");
    facts.setCppName(id, "N::f"); // идемпотентный повтор разрешён
    EXPECT_EQ(facts.cppNameOf(id), "N::f");
    EXPECT_THROW(facts.setCppName(id, "N::g"), trust::ice::InternalCompilerError);

    facts.setCppAliasName(id, "c_symbol");
    facts.setCppAliasName(id, "c_symbol");
    EXPECT_EQ(facts.cppAliasNameOf(id), "c_symbol");
    EXPECT_THROW(facts.setCppAliasName(id, "other"), trust::ice::InternalCompilerError);
}

TEST(DeclCppFactsTest, DistinctDeclarationsKeepDistinctFacts) {
    DeclCppFacts facts;
    const DeclId a = DeclId::fromParts(declarationOwnerHash("m"), 1);
    const DeclId b = DeclId::fromParts(declarationOwnerHash("m"), 2);
    facts.setCppName(a, "A");
    facts.setCppName(b, "B");
    EXPECT_EQ(facts.cppNameOf(a), "A");
    EXPECT_EQ(facts.cppNameOf(b), "B");
    EXPECT_TRUE(facts.cppNameOf(DeclId::fromParts(declarationOwnerHash("m"), 3)).empty());
}

} // namespace
} // namespace trust
