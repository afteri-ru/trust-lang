// test/unit/optimize/level_test.cpp
// Уровень представления и словарь политики: ОДИН X-macro список (`REPR_LEVEL_LIST`, level.hpp)
// задаёт enum, cli-имена (значения флага `-farg-type-limit`), теги и отображаемый текст. Тест
// фиксирует ЕДИНЫЙ источник: cli-имена уровня совпадают со списком, парсинг — roundtrip.
#include "optimize/analysis/classify.hpp"
#include "optimize/analysis/level.hpp"
#include "session/context.hpp"
#include "types/names/type_names.hpp"
#include "types/type_read.hpp"
#include "types/type_system.hpp"
#include "gtest/gtest.h"

#include <cstddef>
#include <memory>
#include <string_view>

namespace trust {
namespace optimize {
namespace {

class ReprLevelFixture : public ::testing::Test {
  protected:
    void SetUp() override {
        m_types = std::make_unique<TypeSystem>(m_ctx.diag(), m_ctx.opts());
        m_ctx.setTypes(m_types.get());
    }

    [[nodiscard]] TypeId typeOf(std::string_view name) const { return m_types->read().getType(name); }

    Context m_ctx;
    std::unique_ptr<TypeSystem> m_types;
};

TEST(ReprLevel, CliNamesComeFromTheSingleList) {
    ASSERT_EQ(kReprLevels.size(), kReprLevelNames.size());
    for (std::size_t i = 0; i < kReprLevels.size(); ++i) {
        const auto level = static_cast<ReprLevel>(i);
        EXPECT_EQ(reprLevelName(level), kReprLevelNames[i]);
        EXPECT_EQ(reprLevelInfo(level).display, kReprLevels[i].display);
    }
}

TEST(ReprLevel, ParseRoundTripsEveryName) {
    for (std::size_t i = 0; i < kReprLevelNames.size(); ++i) {
        EXPECT_TRUE(isValidReprLimitName(kReprLevelNames[i]));
        EXPECT_EQ(static_cast<std::size_t>(parseReprLimit(kReprLevelNames[i]).level()), i);
    }
    EXPECT_FALSE(isValidReprLimitName("wide"));
    EXPECT_FALSE(isValidReprLimitName(""));
}

TEST(ReprLevel, WidenOrderFollowsListOrder) {
    EXPECT_TRUE(exceeds(ReprLevel::Variant, ReprLimit{ReprLevel::Concrete}));
    EXPECT_TRUE(exceeds(ReprLevel::Any, ReprLimit{ReprLevel::Variant}));
    EXPECT_FALSE(exceeds(ReprLevel::Concrete, ReprLimit{ReprLevel::Concrete}));
    EXPECT_FALSE(exceeds(ReprLevel::Variant, ReprLimit{ReprLevel::Any}));
}

TEST(ReprLevel, TagAndDisplayAreDeclaredPerLevel) {
    EXPECT_EQ(reprLevelTag(ReprLevel::Concrete), "T1");
    EXPECT_EQ(reprLevelTag(ReprLevel::Variant), "T2");
    EXPECT_EQ(reprLevelTag(ReprLevel::Any), "T3");
    // `trust::Any` — имя рантайм-носителя (общий для бэкендов), а не форма C++-набора:
    // C++-синтаксис `std::variant<...>` диагностика не печатает.
    EXPECT_EQ(reprLevelDisplay(ReprLevel::Concrete), "concrete");
    EXPECT_EQ(reprLevelDisplay(ReprLevel::Variant), "closed set of incomparable types");
    EXPECT_EQ(reprLevelDisplay(ReprLevel::Any), "trust::Any");
}

// Открытость — ОДИН классификатор (как в `closedUnionOf`): INVALID/Auto/Any → T3, набор → T2.
TEST_F(ReprLevelFixture, OpenAndClosedTypesFollowTheSingleClassifier) {
    const TypeReadModel& reg = m_types->read();
    EXPECT_EQ(valueLevelOf(INVALID_TYPE_ID, reg), ReprLevel::Any);
    EXPECT_EQ(valueLevelOf(typeOf(type_generic::Any), reg), ReprLevel::Any);
    EXPECT_EQ(valueLevelOf(typeOf(type_generic::Auto), reg), ReprLevel::Any);
    EXPECT_EQ(valueLevelOf(typeOf(type::Int32), reg), ReprLevel::Concrete);
    const TypeId set = m_types->interner().getOrCreateTypeSetType("", {{typeOf(type::Int32), {}}, {typeOf(type::StrChar), {}}});
    ASSERT_NE(set, INVALID_TYPE_ID);
    EXPECT_EQ(valueLevelOf(set, reg), ReprLevel::Variant);
}

} // namespace
} // namespace optimize
} // namespace trust