// test/unit/types/type_relation_test.cpp
// Единый движок отношений `~`/`~~`/`~~~`/`<~`/`<~~` (types/call): статический ответ,
// возможность иного рантайм-ответа и признак вакуумного образца.
#include "support/cpp_facts_test_util.hpp"
#include "session/context.hpp"
#include "types/call.hpp"
#include "types/group.hpp"
#include "types/type_data.hpp"
#include "types/type_system.hpp"
#include "types/visibility.hpp"
#include "support/test_decl_ids.hpp"
#include "gtest/gtest.h"

#include <memory>

namespace trust {
namespace {

class TypeRelationFixture : public ::testing::Test {
  protected:
    Context m_ctx;
    std::unique_ptr<TypeSystem> m_types;
    TargetContract m_target;

    void SetUp() override {
        m_types = std::make_unique<TypeSystem>(m_ctx.diag(), m_ctx.opts());
        m_ctx.setTypes(m_types.get());
        test::installTargetFacts(m_ctx, m_target);
    }

    [[nodiscard]] TypeId i32() const { return m_types->read().getType(type::Int32); }
    [[nodiscard]] TypeId i16() const { return m_types->read().getType(type::Int16); }

    [[nodiscard]] TypeId record(std::string_view name, std::vector<TupleElementData> fields = {}, std::vector<BaseClass> bases = {}) {
        return m_types->registrar().defineRecord(name, Group::kStructs, std::move(fields), std::move(bases));
    }

    void method(TypeId owner, std::string_view name, TypeId ret, std::vector<TypeId> params, bool isVirtual = false) {
        m_types->methods().addMethod(owner, name, m_types->interner().getOrCreateFunctionType(ret, std::move(params)), test::nextTestCallableId(), {}, {}, {},
                                     Visibility::Public, isVirtual);
    }

    [[nodiscard]] TypeRelationCheck check(TypeId candidate, TypeId pattern, TypeRelation relation) const {
        return evaluateTypeRelation(m_types->read(), candidate, pattern, relation, nullptr);
    }
};

TEST_F(TypeRelationFixture, NominalStaticAndNonPolymorphicFalse) {
    const TypeId animal = record("Animal", {{"age", QualType::fromTypeId(i32())}});
    const TypeId dog = record("Dog", {{"breed", QualType::fromTypeId(i32())}}, {{animal, Visibility::Public}});
    ASSERT_NE(animal, INVALID_TYPE_ID);
    ASSERT_NE(dog, INVALID_TYPE_ID);

    const TypeRelationCheck up = check(dog, animal, TypeRelation::kNominal);
    EXPECT_TRUE(up.holds);
    EXPECT_FALSE(up.dynamicTypePossible);
    EXPECT_FALSE(up.runtimeMayDiffer);

    const TypeRelationCheck down = check(animal, dog, TypeRelation::kNominal);
    EXPECT_FALSE(down.holds);
    EXPECT_FALSE(down.dynamicTypePossible);
    EXPECT_FALSE(down.runtimeMayDiffer);
    EXPECT_TRUE(down.mismatchReason.has_value());
}

TEST_F(TypeRelationFixture, VirtualMethodMakesNegativeNominalAnswerRuntimePossible) {
    const TypeId base = record("Base");
    const TypeId derived = record("Derived", {}, {{base, Visibility::Public}});
    method(base, "f", i32(), {}, /*isVirtual=*/true);

    const TypeRelationCheck down = check(base, derived, TypeRelation::kNominal);
    EXPECT_FALSE(down.holds);
    EXPECT_TRUE(down.dynamicTypePossible);
    EXPECT_TRUE(down.runtimeMayDiffer);
}

TEST_F(TypeRelationFixture, FieldsLooseAndStrict) {
    const TypeId animal = record("Animal", {{"age", QualType::fromTypeId(i32())}});
    const TypeId dog = record("Dog", {{"breed", QualType::fromTypeId(i32())}}, {{animal, Visibility::Public}});
    const TypeId other = record("Other", {{"x", QualType::fromTypeId(i32())}});

    const TypeRelationCheck loose = check(dog, animal, TypeRelation::kFieldsLoose);
    EXPECT_TRUE(loose.holds);
    EXPECT_FALSE(loose.patternRequirementsEmpty);
    EXPECT_FALSE(loose.runtimeMayDiffer);

    const TypeRelationCheck missing = check(dog, other, TypeRelation::kFieldsLoose);
    EXPECT_FALSE(missing.holds);
    EXPECT_TRUE(missing.mismatchReason.has_value());

    const TypeRelationCheck strictDog = check(dog, dog, TypeRelation::kFieldsStrict);
    EXPECT_TRUE(strictDog.holds);

    const TypeRelationCheck strictAnimal = check(dog, animal, TypeRelation::kFieldsStrict);
    EXPECT_FALSE(strictAnimal.holds) << "Dog has an extra field";
}

TEST_F(TypeRelationFixture, InterfaceLooseAndStrict) {
    const TypeId req = record("ReqS");
    const TypeId wide = record("Wide");
    method(req, "f", i32(), {i16()});
    method(wide, "f", i32(), {i32()});

    const TypeRelationCheck loose = check(wide, req, TypeRelation::kIfaceLoose);
    EXPECT_TRUE(loose.holds) << "Int16 parameter is contravariantly compatible with Int32";
    EXPECT_FALSE(loose.patternRequirementsEmpty);

    const TypeRelationCheck strict = check(wide, req, TypeRelation::kIfaceStrict);
    EXPECT_FALSE(strict.holds) << "strict signatures differ";
}

TEST_F(TypeRelationFixture, InterfaceStrictRejectsExtraMethod) {
    const TypeId iv = record("IV");
    const TypeId extra = record("Extra");
    method(iv, "v", i32(), {});
    method(extra, "v", i32(), {});
    method(extra, "w", i32(), {});

    EXPECT_TRUE(check(extra, iv, TypeRelation::kIfaceLoose).holds);
    EXPECT_FALSE(check(extra, iv, TypeRelation::kIfaceStrict).holds);
}

TEST_F(TypeRelationFixture, VacuousPatternsAreReported) {
    const TypeId empty = record("Empty");
    const TypeId dog = record("Dog", {{"age", QualType::fromTypeId(i32())}});

    const TypeRelationCheck fields = check(dog, empty, TypeRelation::kFieldsLoose);
    EXPECT_TRUE(fields.holds);
    EXPECT_TRUE(fields.patternRequirementsEmpty);

    const TypeRelationCheck iface = check(dog, empty, TypeRelation::kIfaceLoose);
    EXPECT_TRUE(iface.holds);
    EXPECT_TRUE(iface.patternRequirementsEmpty);
}

TEST_F(TypeRelationFixture, VacuousLooseFieldPatternIsAlwaysTrue) {
    // Пустой образец «нет требований» допустим: нестрогая полевая проверка вакуумно истинна даже
    // для не-record кандидата (публичных полей может не быть). Решается ЕДИНЫМ движком.
    const TypeRelationCheck onInt = evaluateTypeRelationWithRequirements(m_types->read(), i32(), {}, TypeRelation::kFieldsLoose, "empty pattern", nullptr);
    EXPECT_TRUE(onInt.holds);
    EXPECT_TRUE(onInt.patternRequirementsEmpty);
}

TEST_F(TypeRelationFixture, InvalidTypesAreNotSilentlyFalse) {
    const TypeId dog = record("Dog", {{"age", QualType::fromTypeId(i32())}});
    const TypeRelationCheck invalid = check(INVALID_TYPE_ID, dog, TypeRelation::kNominal);
    EXPECT_FALSE(invalid.holds);
    EXPECT_TRUE(invalid.mismatchReason.has_value());
}

TEST(TypeRelationGlyphs, SingleGlyphMapping) {
    EXPECT_EQ(typeRelationOfGlyph(spell::kTypeInherits), TypeRelation::kNominal);
    EXPECT_EQ(typeRelationOfGlyph(spell::kTypeFields), TypeRelation::kFieldsLoose);
    EXPECT_EQ(typeRelationOfGlyph(spell::kTypeFieldsStrict), TypeRelation::kFieldsStrict);
    EXPECT_EQ(typeRelationOfGlyph(spell::kTypeIface), TypeRelation::kIfaceLoose);
    EXPECT_EQ(typeRelationOfGlyph(spell::kTypeIfaceStrict), TypeRelation::kIfaceStrict);
}

} // namespace
} // namespace trust