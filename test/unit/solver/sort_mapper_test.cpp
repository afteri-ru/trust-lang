#include "solver/vc/sort_mapper.hpp"
#include "session/context.hpp"
#include "session/run_services.hpp"
#include "support/cpp_facts_test_util.hpp"
#include "target/target.hpp"
#include "types/names.hpp"
#include "types/type_system.hpp"

#include <gtest/gtest.h>
#include <memory>

namespace trust {
namespace {

// Единственный аксессор знака целого: signed/unsigned — значение, не-целый — nullopt,
// невалидный TypeId — ICE ([diag.fail-closed]/AGENTS §5: без тихого fallback).
class SortMapperTest : public ::testing::Test {
  protected:
    void SetUp() override {
        m_types = std::make_unique<TypeSystem>(m_ctx.diag(), m_ctx.opts());
        m_ctx.setTypes(m_types.get());
        m_target = std::make_unique<TargetContract>();
        m_ctx.setTarget(m_target.get());
        test::seedIntrinsicCppFacts(*m_target, m_ctx.readTypes());
    }

    [[nodiscard]] RunServices services() {
        return RunServices{m_ctx.readTypes(),    m_ctx.diag(),   m_ctx.source(),         m_ctx.attrs(),     m_ctx.opts(),
                           m_ctx.declCppFacts(), m_ctx.target(), m_ctx.moduleResolver(), &m_ctx.declNodes()};
    }

    Context m_ctx;
    std::unique_ptr<TypeSystem> m_types;
    std::unique_ptr<TargetContract> m_target;
};

TEST_F(SortMapperTest, SignedIntegers) {
    const RunServices run = services();
    const solver::SortMapper sorts(run);
    EXPECT_EQ(sorts.integerSignOf(m_ctx.readTypes().getType(type::Int32)), true);
    EXPECT_EQ(sorts.integerSignOf(m_ctx.readTypes().getType(type::Int64)), true);
}

TEST_F(SortMapperTest, UnsignedIntegers) {
    const RunServices run = services();
    const solver::SortMapper sorts(run);
    EXPECT_EQ(sorts.integerSignOf(m_ctx.readTypes().getType(type::UInt32)), false);
    EXPECT_EQ(sorts.integerSignOf(m_ctx.readTypes().getType(type::UInt64)), false);
}

TEST_F(SortMapperTest, NonIntegerHasNoSign) {
    const RunServices run = services();
    const solver::SortMapper sorts(run);
    EXPECT_EQ(sorts.integerSignOf(m_ctx.readTypes().getType(type::Bool)), std::nullopt);
    EXPECT_EQ(sorts.integerSignOf(m_ctx.readTypes().getType(type::Float64)), std::nullopt);
    EXPECT_EQ(sorts.integerSignOf(m_ctx.readTypes().getType(type::StrChar)), std::nullopt);
}

TEST_F(SortMapperTest, UnknownTypeHasNoAnswer) {
    const RunServices run = services();
    const solver::SortMapper sorts(run);
    // Неизвестный TypeId — не «не знаковый»: ответа нет (вызывающий решает явно).
    EXPECT_EQ(sorts.integerSignOf(INVALID_TYPE_ID), std::nullopt);
}

} // namespace
} // namespace trust