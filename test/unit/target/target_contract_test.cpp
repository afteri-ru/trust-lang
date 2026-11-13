#include "session/context.hpp"
#include "target/target.hpp"

#include <gtest/gtest.h>

namespace trust {
namespace {

/// Новый контракт цели: `DeclCppFacts` живёт в `TargetContract` (вне языковой модели), не в `types`.
TEST(TargetContractTest, DeclFactsRoundTrip) {
    TargetContract target;
    DeclCppFacts& facts = target.declCppFacts();
    const DeclId id = DeclId::fromParts(7u, 3u);
    facts.setCppName(id, "std::sqrt");
    EXPECT_EQ(facts.cppNameOf(id), "std::sqrt");
    EXPECT_TRUE(facts.cppNameOf(DeclId::fromParts(7u, 4u)).empty());
}

/// Порт доступа: `Context::declCppFacts()` — та же зона, что `Context::target().declCppFacts()`.
TEST(TargetContractTest, ContextPortIsInjected) {
    Context ctx;
    TargetContract target;
    ctx.setTarget(&target);
    const DeclId id = DeclId::fromParts(1u, 1u);
    ctx.declCppFacts().setCppName(id, "ext");
    EXPECT_EQ(ctx.target().declCppFacts().cppNameOf(id), "ext");
    EXPECT_EQ(&ctx.declCppFacts(), &target.declCppFacts());
}

/// Целевой C++-шаблон, унифицируемый с `:Array` (mutable → std::vector, const → std::array),
/// — целевой факт бэкенда (R37): `TargetContract::isArrayUnifiedTemplate`.
TEST(TargetContractTest, ArrayUnifiedTemplatesAreTargetFacts) {
    EXPECT_TRUE(TargetContract::isArrayUnifiedTemplate("std::vector"));
    EXPECT_TRUE(TargetContract::isArrayUnifiedTemplate("std::array"));
    EXPECT_FALSE(TargetContract::isArrayUnifiedTemplate("std::vector<int>"));
    EXPECT_FALSE(TargetContract::isArrayUnifiedTemplate("std::pair"));
    EXPECT_FALSE(TargetContract::isArrayUnifiedTemplate(""));
}

} // namespace
} // namespace trust
