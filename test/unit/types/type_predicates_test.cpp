// test/unit/types/type_predicates_test.cpp
// Единый предикат структурного кортежа (isTupleType) рядом с isEnumType/isVariantType.
#include "types/type_system.hpp"
#include "types/type_id.hpp"
#include "session/context.hpp"

#include "gtest/gtest.h"

#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace trust {
namespace {

class TypePredicatesFixture : public ::testing::Test {
  protected:
    void SetUp() override {
        m_types = std::make_unique<TypeSystem>(m_ctx.diag(), m_ctx.opts());
        m_ctx.setTypes(m_types.get());
    }
    Context m_ctx;
    std::unique_ptr<TypeSystem> m_types;
};

TEST_F(TypePredicatesFixture, IsTupleTypeOnlyTuple) {
    TypeSystem& reg = *m_types;
    const TypeId int32 = reg.read().getType(type::Int32);
    std::vector<std::pair<std::string, QualType>> elems;
    elems.emplace_back("a", QualType::fromTypeId(int32));
    const TypeId tuple = reg.interner().getOrCreateTupleType(std::move(elems));
    ASSERT_NE(tuple, INVALID_TYPE_ID);

    EXPECT_TRUE(isTupleType(tuple, reg));
    EXPECT_FALSE(isEnumType(tuple, reg));
    EXPECT_FALSE(isVariantType(tuple, reg));
    EXPECT_FALSE(isTupleType(int32, reg));
    EXPECT_FALSE(isTupleType(INVALID_TYPE_ID, reg));
}

} // namespace
} // namespace trust