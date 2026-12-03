// test/unit/analysis/type_check_metadata_test.cpp
// Единый вывод RuntimeMetadataNeed из TypeCheckPlan: битовые возможности и их комбинации.
#include "analysis/type_check_metadata.hpp"
#include "ast/ast_nodes.hpp"

#include <gtest/gtest.h>

#include <memory>

namespace trust {
namespace {

TEST(TypeCheckMetadata, PlanNeeds) {
    EXPECT_EQ(runtimeMetadataNeedOf(TypeCheckPlan::folded(true)), RuntimeMetadataNeed::kNone);
    EXPECT_EQ(runtimeMetadataNeedOf(TypeCheckPlan::runtimeNominal(TypeId::fromRaw(1))), RuntimeMetadataNeed::kNone);
    EXPECT_EQ(runtimeMetadataNeedOf(TypeCheckPlan::runtimeNominalAnyExact(TypeId::fromRaw(1))), RuntimeMetadataNeed::kNone);
    EXPECT_EQ(runtimeMetadataNeedOf(TypeCheckPlan::runtimeNominalAnyPresent(TypeId::fromRaw(1))), RuntimeMetadataNeed::kNone);
    EXPECT_EQ(runtimeMetadataNeedOf(TypeCheckPlan::runtimeNominalAnyDescriptor(TypeId::fromRaw(1))), RuntimeMetadataNeed::kDescriptor);

    const RuntimeMetadataNeed iface = runtimeMetadataNeedOf(TypeCheckPlan::runtimeInterface(TypeId::fromRaw(1), false));
    EXPECT_TRUE(hasRuntimeMetadataNeed(iface, RuntimeMetadataNeed::kDescriptor));
    EXPECT_TRUE(hasRuntimeMetadataNeed(iface, RuntimeMetadataNeed::kMethods));

    const RuntimeMetadataNeed name = runtimeMetadataNeedOf(TypeCheckPlan::runtimeName(false, false));
    EXPECT_TRUE(hasRuntimeMetadataNeed(name, RuntimeMetadataNeed::kDescriptor));
    EXPECT_TRUE(hasRuntimeMetadataNeed(name, RuntimeMetadataNeed::kNames));
    EXPECT_FALSE(hasRuntimeMetadataNeed(name, RuntimeMetadataNeed::kMethods));

    const RuntimeMetadataNeed ifaceName = runtimeMetadataNeedOf(TypeCheckPlan::runtimeName(true, true));
    EXPECT_TRUE(hasRuntimeMetadataNeed(ifaceName, RuntimeMetadataNeed::kDescriptor));
    EXPECT_TRUE(hasRuntimeMetadataNeed(ifaceName, RuntimeMetadataNeed::kMethods));
    EXPECT_TRUE(hasRuntimeMetadataNeed(ifaceName, RuntimeMetadataNeed::kNames));
}

TEST(TypeCheckMetadata, MatchPatternPlansAreAggregated) {
    auto match = std::make_shared<MatchStmt>();
    match->setKind(ParserToken::Kind::MatchingStmt);
    match->m_op = MatchOp::TypeIface;
    MatchStmt::MatchCase matchCase;
    matchCase.patterns.push_back(MatchStmt::MatchCasePattern{nullptr, TypeCheckPlan::runtimeInterface(TypeId::fromRaw(1), false)});
    matchCase.patterns.push_back(MatchStmt::MatchCasePattern{nullptr, TypeCheckPlan::folded(true)});
    match->m_cases.push_back(std::move(matchCase));

    const RuntimeMetadataNeed need = runtimeMetadataNeedOf(*match);
    EXPECT_TRUE(hasRuntimeMetadataNeed(need, RuntimeMetadataNeed::kDescriptor));
    EXPECT_TRUE(hasRuntimeMetadataNeed(need, RuntimeMetadataNeed::kMethods));
    EXPECT_FALSE(hasRuntimeMetadataNeed(need, RuntimeMetadataNeed::kNames));
}

} // namespace
} // namespace trust