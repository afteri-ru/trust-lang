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

/// Ширина символа — целевой факт: `wchar_t` зависит от ЦЕЛЕВОГО triple (не от хоста).
TEST(TargetContractTest, CharWidthOfIsTargetFact) {
    EXPECT_EQ(TargetContract().charWidthOf("char"), 8u);
    EXPECT_EQ(TargetContract().charWidthOf("char8_t"), 8u);
    EXPECT_EQ(TargetContract().charWidthOf("char16_t"), 16u);
    EXPECT_EQ(TargetContract().charWidthOf("char32_t"), 32u);
    EXPECT_EQ(TargetContract().charWidthOf("wchar_t"), static_cast<std::uint32_t>(sizeof(wchar_t) * 8)); // хост-цель
    EXPECT_EQ(TargetContract().charWidthOf("std::string"), std::nullopt);
    EXPECT_EQ(TargetContract().charWidthOf(""), std::nullopt);

    TargetInfo windows;
    windows.triple = "x86_64-w64-windows-gnu";
    EXPECT_EQ(TargetContract(windows).charWidthOf("wchar_t"), 16u);
    TargetInfo linuxTarget;
    linuxTarget.triple = "x86_64-unknown-linux-gnu";
    EXPECT_EQ(TargetContract(linuxTarget).charWidthOf("wchar_t"), 32u);
}

} // namespace
} // namespace trust
