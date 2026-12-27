// test/unit/types/ref_modifiers_test.cpp
// Оси-модификаторы ссылочного узла (RefTypeData): единый перечень/аксессоры (`ref_modifiers.hpp`),
// identity, обход, матрица применимости; capability политики доступа (`accessPolicyCapabilityOf`).

#include "types/access_policy.hpp"
#include "types/type/data_payload.hpp"
#include "types/type/ref_modifiers.hpp"
#include "types/type/type_traversal.hpp"
#include "types/typekind.hpp"
#include "session/context.hpp"
#include "types/type_system.hpp"

#include "gtest/gtest.h"

#include <memory>
#include <vector>

namespace trust {
namespace {

class RefModifiersTest : public ::testing::Test {
  protected:
    void SetUp() override {
        m_types = std::make_unique<TypeSystem>(m_ctx.diag(), m_ctx.opts());
        m_ctx.setTypes(m_types.get());
    }

    Context m_ctx;
    std::unique_ptr<TypeSystem> m_types;
};

TEST_F(RefModifiersTest, AccessPolicyIsPartOfIdentityAndReadOnlyThroughAccessor) {
    TypeSystem& reg = *m_types;
    const TypeId base = reg.read().getType("Int32");
    const auto p1 = reg.read().findType("AccessMutex");
    const auto p2 = reg.read().findType("AccessRwMutex");
    ASSERT_TRUE(p1.has_value());
    ASSERT_TRUE(p2.has_value());
    ASSERT_NE(*p1, *p2);

    const TypeId plain = reg.interner().applyRefType(base, RefType::kShared);
    const TypeId withP1 = reg.interner().applyRefType(base, RefType::kShared, INVALID_TYPE_ID, *p1);
    const TypeId withP1Again = reg.interner().applyRefType(base, RefType::kShared, INVALID_TYPE_ID, *p1);
    const TypeId withP2 = reg.interner().applyRefType(base, RefType::kShared, INVALID_TYPE_ID, *p2);

    EXPECT_EQ(withP1, withP1Again);
    EXPECT_NE(withP1, plain);
    EXPECT_NE(withP1, withP2);
    EXPECT_EQ(refAccessPolicyOf(reg.read().store(), withP1), *p1);
    EXPECT_EQ(refAccessPolicyOf(reg.read().store(), plain), INVALID_TYPE_ID);

    // Обход type-полей видит policy как type-ребёнка (подстановка/сбор идут одним обходом).
    const auto* data = reg.read().store().getTypeDataAs<RefTypeData>(withP1);
    ASSERT_NE(data, nullptr);
    bool sawPolicy = false;
    forEachTypeChild(TypeData{*data}, [&](TypeId child) {
        if (child == *p1) {
            sawPolicy = true;
        }
    });
    EXPECT_TRUE(sawPolicy);
}

TEST_F(RefModifiersTest, AccessPolicyCapabilityIsSingleOwnerRead) {
    TypeSystem& reg = *m_types;
    const auto mutex = reg.read().findType("AccessMutex");
    ASSERT_TRUE(mutex.has_value());
    const auto capability = accessPolicyCapabilityOf(reg.read().store(), *mutex);
    ASSERT_TRUE(capability.has_value());
    EXPECT_TRUE(capability->threadSafe);
    EXPECT_TRUE(capability->threadSafe);
    EXPECT_FALSE(capability->singleThread);
    const TypeId int32 = reg.read().getType("Int32");
    EXPECT_FALSE(accessPolicyCapabilityOf(reg.read().store(), int32).has_value());
    EXPECT_FALSE(accessPolicyCapabilityOf(reg.read().store(), INVALID_TYPE_ID).has_value());
}

TEST_F(RefModifiersTest, ApplicabilityMatrixAndAxisAccessors) {
    constexpr RefType kAllKinds[] = {
#define TRUST_REF_MODIFIER_TEST_KIND(kind, name, value) RefType::kind,
        TRUST_REF_TYPE_TYPES(TRUST_REF_MODIFIER_TEST_KIND)
#undef TRUST_REF_MODIFIER_TEST_KIND
    };
    for (const RefType kind : kAllKinds) {
        for (const RefModifierAxis axis : {RefModifierAxis::kDeleter, RefModifierAxis::kAccessPolicy, RefModifierAxis::kImpl}) {
            const bool expectDeleter = axis == RefModifierAxis::kDeleter && (kind == RefType::kUnique || kind == RefType::kShared);
            const bool expectPolicy =
                (axis == RefModifierAxis::kAccessPolicy || axis == RefModifierAxis::kImpl) && (kind == RefType::kShared || kind == RefType::kWeak);
            EXPECT_EQ(refModifierApplicable(kind, axis), expectDeleter || expectPolicy) << refTypeName(kind) << " axis " << static_cast<int>(axis);
            EXPECT_FALSE(refModifierCode(axis).empty());
        }
    }

    TypeSystem& reg = *m_types;
    const TypeId base = reg.read().getType("Int32");
    const TypeId policy = reg.read().getType("AccessMutex");
    const TypeId impl = reg.read().getType("AccessRwMutex");
    RefTypeData data{base, INVALID_TYPE_ID, INVALID_TYPE_ID, INVALID_TYPE_ID};
    setRefModifier(data, RefModifierAxis::kImpl, impl);
    setRefModifier(data, RefModifierAxis::kAccessPolicy, policy);
    EXPECT_EQ(refModifierOf(data, RefModifierAxis::kDeleter), INVALID_TYPE_ID);
    EXPECT_EQ(refModifierOf(data, RefModifierAxis::kAccessPolicy), policy);
    EXPECT_EQ(refModifierOf(data, RefModifierAxis::kImpl), impl);
    std::vector<int> visitedAxes;
    forEachRefModifier(data, [&](RefModifierAxis axis, TypeId) { visitedAxes.push_back(static_cast<int>(axis)); });
    ASSERT_EQ(visitedAxes.size(), 2u);
    EXPECT_EQ(visitedAxes[0], static_cast<int>(RefModifierAxis::kAccessPolicy));
    EXPECT_EQ(visitedAxes[1], static_cast<int>(RefModifierAxis::kImpl));
}

} // namespace
} // namespace trust
