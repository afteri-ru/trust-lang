// test/unit/types/type_set_type_test.cpp
// Набор допустимых типов как самостоятельный тип: идентичность по СОСТАВУ (ветки и исключения),
// а не по имени объявления. Именованный набор (`Name ::= :A + :B;`) и эквивалентный inline-набор
// обязаны давать ОДИН TypeId. Плюс граница типового параметра `T:Bound`: набор входит в
// identity параметра (TemplateParamTag::bound).
#include "support/cpp_facts_test_util.hpp"
#include "session/context.hpp"
#include "types/group.hpp"
#include "types/type_data.hpp"
#include "types/type_system.hpp"
#include "types/typekind.hpp"
#include "gtest/gtest.h"

#include <memory>
#include <vector>

namespace trust {
namespace {

class TypeSetTypeFixture : public ::testing::Test {
  protected:
    Context m_ctx;
    std::unique_ptr<TypeSystem> m_types;
    TargetContract m_target;
    void SetUp() override {
        m_types = std::make_unique<TypeSystem>(m_ctx.diag(), m_ctx.opts());
        m_ctx.setTypes(m_types.get());
        test::installTargetFacts(m_ctx, m_target);
    }
};

TEST_F(TypeSetTypeFixture, CompositionDefinesIdentityNotName) {
    TypeSystem& reg = *m_types;
    const TypeId i8 = reg.read().getType("Int8");
    const TypeId f64 = reg.read().getType("Float64");
    ASSERT_NE(i8, INVALID_TYPE_ID);
    ASSERT_NE(f64, INVALID_TYPE_ID);
    // Цепочки из разных групп несравнимы (иначе набор невалиден по правилу главных типов).
    const std::vector<TypeSetBranchData> branches{{i8, {}}, {f64, {}}};
    // Имя объявления — только диагностика: разные имена при одном составе → ОДИН TypeId.
    const TypeId named = reg.interner().getOrCreateTypeSetType("combi", branches);
    const TypeId anonymous = reg.interner().getOrCreateTypeSetType("", branches);
    ASSERT_NE(named, INVALID_TYPE_ID);
    EXPECT_EQ(named, anonymous);
    const auto* data = reg.read().store().getTypeDataAs<TypeSetTypeData>(named);
    ASSERT_NE(data, nullptr);
    ASSERT_EQ(data->branches.size(), 2u);
    EXPECT_EQ(data->branches[0].root, i8); // канонический порядок: Int8 раньше Float64
    EXPECT_EQ(data->branches[1].root, f64);
}

TEST_F(TypeSetTypeFixture, ExclusionsArePartOfIdentity) {
    TypeSystem& reg = *m_types;
    const TypeId i8 = reg.read().getType("Int8");
    const TypeId i16 = reg.read().getType("Int16");
    // Исключение входит в identity: `:Int16` != `:Int16 - :Int8` (исключение — строго уже головного).
    const std::vector<TypeSetBranchData> plain{{i16, {}}};
    const std::vector<TypeSetBranchData> excluding{{i16, {i8}}};
    EXPECT_NE(reg.interner().getOrCreateTypeSetType("", plain), reg.interner().getOrCreateTypeSetType("", excluding));
}

TEST_F(TypeSetTypeFixture, NamedSetHasOwnGroupAndName) {
    TypeSystem& reg = *m_types;
    const TypeId i8 = reg.read().getType("Int8");
    const TypeId set = reg.interner().getOrCreateTypeSetType("Combi", {{i8, {}}});
    ASSERT_NE(set, INVALID_TYPE_ID);
    EXPECT_EQ(typeGroupOf(reg.read().store().desugaredTypeId(set)), Group::kTypeSets);
    EXPECT_EQ(reg.read().store().nameOf(set), "Combi");
}

TEST_F(TypeSetTypeFixture, BranchAndExclusionOrderIsNotPartOfIdentity) {
    TypeSystem& reg = *m_types;
    const TypeId i8 = reg.read().getType("Int8");
    const TypeId i16 = reg.read().getType("Int16");
    const TypeId i64 = reg.read().getType("Int64");
    const TypeId f64 = reg.read().getType("Float64");
    ASSERT_NE(i8, INVALID_TYPE_ID);
    ASSERT_NE(i16, INVALID_TYPE_ID);
    ASSERT_NE(i64, INVALID_TYPE_ID);
    ASSERT_NE(f64, INVALID_TYPE_ID);
    // Набор — коммутативное объединение: порядок веток на identity НЕ влияет (типы из разных групп
    // не покрывают друг друга, поэтому обе записи допустимы).
    EXPECT_EQ(reg.interner().getOrCreateTypeSetType("", {{i8, {}}, {f64, {}}}), reg.interner().getOrCreateTypeSetType("", {{f64, {}}, {i8, {}}}));
    // Порядок исключений внутри ветки и их дубли также не входят в identity.
    const TypeId ae = reg.interner().getOrCreateTypeSetType("", {{i64, {i8, i16}}});
    const TypeId ea = reg.interner().getOrCreateTypeSetType("", {{i64, {i16, i8}}});
    const TypeId dup = reg.interner().getOrCreateTypeSetType("", {{i64, {i8, i16, i8}}});
    EXPECT_EQ(ae, ea);
    EXPECT_EQ(ae, dup);
}

TEST_F(TypeSetTypeFixture, TemplateParamBoundEntersIdentity) {
    TypeSystem& reg = *m_types;
    const TypeId i8 = reg.read().getType("Int8");
    const TypeId bound = reg.interner().getOrCreateTypeSetType("", {{i8, {}}});
    const TypeId plain = reg.interner().getOrCreateTemplateParamType("T");
    const TypeId bounded = reg.interner().getOrCreateTemplateParamType("T", INVALID_TYPE_ID, 0, 0, bound);
    ASSERT_NE(plain, INVALID_TYPE_ID);
    ASSERT_NE(bounded, INVALID_TYPE_ID);
    // Граница входит в identity: `<T>` и `<T:Int8>` — РАЗНЫЕ типы; одинаковая граница
    // интернируется в один TypeId.
    EXPECT_NE(plain, bounded);
    EXPECT_EQ(bounded, reg.interner().getOrCreateTemplateParamType("T", INVALID_TYPE_ID, 0, 0, bound));
    const auto* td = reg.read().store().getTypeDataAs<TemplateParamTypeData>(bounded);
    ASSERT_NE(td, nullptr);
    EXPECT_EQ(td->bound, bound);
}

} // namespace
} // namespace trust
