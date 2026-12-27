// test/unit/types/dependent_type_test.cpp
// Единый предикат зависимого типа (types/registry/dependent_type.hpp): атрибут по TypeId,
// наследование, контейнерный элементный тип, Tuple, abstract native template.
#include "types/registry/dependent_type.hpp"
#include "types/registry/structural_interner.hpp"
#include "types/type_system.hpp"
#include "types/type_registry_fixture.hpp"

#include "gtest/gtest.h"

#include <string>
#include <utility>
#include <vector>

namespace trust {
namespace {

using test::TypeSystemFixture;

TEST_F(TypeSystemFixture, MarkedTypeIsDependentByTypeId) {
    TypeSystem& reg = types();
    const TypeId int32 = reg.read().getType(type::Int32);
    EXPECT_FALSE(isDependentViewType(int32, reg.read(), reg.annotations()));
    reg.annotations().markDependentType(reg.read().store().desugaredTypeId(int32));
    EXPECT_TRUE(isDependentTypeContract(int32, reg.read(), reg.annotations()));
    EXPECT_TRUE(isDependentViewType(int32, reg.read(), reg.annotations()));
}

TEST_F(TypeSystemFixture, InheritancePropagatesDependentContract) {
    TypeSystem& reg = types();
    const TypeId base = reg.registrar().defineRecord("DepBase", Group::kClassDefs, {});
    const TypeId derived = reg.registrar().defineRecord("DepDerived", Group::kClassDefs, {}, {BaseClass{base, Visibility::Public}});
    const TypeId plain = reg.registrar().defineRecord("PlainBase", Group::kClassDefs, {});
    const TypeId plainDerived = reg.registrar().defineRecord("PlainDerived", Group::kClassDefs, {}, {BaseClass{plain, Visibility::Public}});
    reg.annotations().markDependentType(reg.read().store().desugaredTypeId(base));
    EXPECT_TRUE(isDependentTypeContract(derived, reg.read(), reg.annotations()));
    EXPECT_FALSE(isDependentTypeContract(plain, reg.read(), reg.annotations()));
    EXPECT_FALSE(isDependentTypeContract(plainDerived, reg.read(), reg.annotations()));
}

TEST_F(TypeSystemFixture, ContainerElementTypeMakesDependentViewHolder) {
    TypeSystem& reg = types();
    const TypeId span = reg.registrar().defineRecord("DepSpan", Group::kStructs, {});
    const TypeId plain = reg.read().getType(type::Int32);
    reg.annotations().markDependentType(reg.read().store().desugaredTypeId(span));
    const TypeId tmpl = reg.registrar().registerNativeTemplate("DTestVec", {});
    ASSERT_NE(tmpl, INVALID_TYPE_ID);
    reg.annotations().markContainerType(reg.read().store().desugaredTypeId(tmpl));
    const TypeId holder = reg.interner().getOrCreateNativeTemplateType(tmpl, {span});
    const TypeId plainHolder = reg.interner().getOrCreateNativeTemplateType(tmpl, {plain});
    EXPECT_TRUE(isContainerType(holder, reg.read(), reg.annotations()));
    EXPECT_TRUE(hasDependentElementType(holder, reg.read(), reg.annotations()));
    EXPECT_TRUE(isDependentViewType(holder, reg.read(), reg.annotations()));
    EXPECT_FALSE(hasDependentElementType(plainHolder, reg.read(), reg.annotations()));
    EXPECT_FALSE(isDependentViewType(plainHolder, reg.read(), reg.annotations()));
}

TEST_F(TypeSystemFixture, NativeTemplateWithoutContainerMarkIsNotContainer) {
    TypeSystem& reg = types();
    const TypeId span = reg.registrar().defineRecord("DepSpanNoMark", Group::kStructs, {});
    reg.annotations().markDependentType(reg.read().store().desugaredTypeId(span));
    const TypeId tmpl = reg.registrar().registerNativeTemplate("DTestBox", {});
    ASSERT_NE(tmpl, INVALID_TYPE_ID);
    // Без @[container@] шаблон не контейнер: зависимый аргумент не делает его dependent-view.
    const TypeId holder = reg.interner().getOrCreateNativeTemplateType(tmpl, {span});
    EXPECT_FALSE(isContainerType(holder, reg.read(), reg.annotations()));
    EXPECT_FALSE(hasDependentElementType(holder, reg.read(), reg.annotations()));
    EXPECT_FALSE(isDependentViewType(holder, reg.read(), reg.annotations()));
}

TEST_F(TypeSystemFixture, AbstractTemplateMarkPropagatesToInstance) {
    TypeSystem& reg = types();
    const TypeId tmpl = reg.registrar().registerNativeTemplate("DTestIter", {});
    ASSERT_NE(tmpl, INVALID_TYPE_ID);
    reg.annotations().markDependentType(reg.read().store().desugaredTypeId(tmpl));
    const TypeId instance = reg.interner().getOrCreateNativeTemplateType(tmpl, {reg.read().getType(type::Int32)});
    EXPECT_TRUE(isDependentTypeContract(instance, reg.read(), reg.annotations()));
    EXPECT_TRUE(isDependentViewType(instance, reg.read(), reg.annotations()));
}

TEST_F(TypeSystemFixture, ContainerMarkPropagatesToRecordTemplateInstance) {
    TypeSystem& reg = types();
    const TypeId span = reg.registrar().defineRecord("DepSpanRecElem", Group::kStructs, {});
    reg.annotations().markDependentType(reg.read().store().desugaredTypeId(span));
    const TypeId t = reg.interner().getOrCreateTemplateParamType("T");
    const TypeId tmpl = reg.registrar().declareRecord("DTestRecContainer", Group::kClassDefs, /*isTemplate=*/true);
    ASSERT_NE(tmpl, INVALID_TYPE_ID);
    reg.registrar().setRecordTemplateParams(tmpl, {t});
    ASSERT_NE(reg.registrar().defineRecord("DTestRecContainer", Group::kClassDefs, {{"v", QualType::fromTypeId(t)}}), INVALID_TYPE_ID);
    reg.annotations().markContainerType(reg.read().store().desugaredTypeId(tmpl));
    const TypeId inst = reg.interner().getOrCreateRecordTemplateInstance(tmpl, {span});
    ASSERT_NE(inst, INVALID_TYPE_ID);
    EXPECT_TRUE(isContainerType(inst, reg.read(), reg.annotations()));
    EXPECT_TRUE(hasDependentElementType(inst, reg.read(), reg.annotations()));
    EXPECT_TRUE(isDependentViewType(inst, reg.read(), reg.annotations()));
}

TEST_F(TypeSystemFixture, TupleWithDependentElementIsDependentView) {
    TypeSystem& reg = types();
    const TypeId span = reg.registrar().defineRecord("DepTupleElem", Group::kStructs, {});
    reg.annotations().markDependentType(reg.read().store().desugaredTypeId(span));
    std::vector<std::pair<std::string, QualType>> deps;
    deps.emplace_back("v", QualType::fromTypeId(span));
    const TypeId depTuple = reg.interner().getOrCreateTupleType(std::move(deps));
    std::vector<std::pair<std::string, QualType>> plainElems;
    plainElems.emplace_back("v", QualType::fromTypeId(reg.read().getType(type::Int32)));
    const TypeId plainTuple = reg.interner().getOrCreateTupleType(std::move(plainElems));
    EXPECT_TRUE(isContainerType(depTuple, reg.read(), reg.annotations()));
    EXPECT_TRUE(hasDependentElementType(depTuple, reg.read(), reg.annotations()));
    EXPECT_FALSE(hasDependentElementType(plainTuple, reg.read(), reg.annotations()));
}

TEST_F(TypeSystemFixture, DictionaryIsDynamicDependentElementCarrier) {
    TypeSystem& reg = types();
    const std::optional<TypeId> dictId = reg.read().findType(type::Dict);
    ASSERT_TRUE(dictId.has_value());
    // Структурный Dictionary — контейнер без объявленного элементного типа: статический
    // элементный тип не вычисляется, но как динамический носитель значений он зависимость держит.
    EXPECT_TRUE(isContainerType(*dictId, reg.read(), reg.annotations()));
    EXPECT_FALSE(hasDependentElementType(*dictId, reg.read(), reg.annotations()));
    EXPECT_TRUE(containerHoldsDependentElements(*dictId, reg.read(), reg.annotations()));
    EXPECT_FALSE(isDependentViewType(*dictId, reg.read(), reg.annotations()));
    const TypeId int32 = reg.read().getType(type::Int32);
    EXPECT_FALSE(isContainerType(int32, reg.read(), reg.annotations()));
    EXPECT_FALSE(containerHoldsDependentElements(int32, reg.read(), reg.annotations()));
}

TEST_F(TypeSystemFixture, ViewValueTypeCoversNativeAndDependent) {
    TypeSystem& reg = types();
    const TypeId int32 = reg.read().getType(type::Int32);
    EXPECT_FALSE(isViewValueType(int32, reg.read(), reg.annotations()));
    const TypeId ptr = reg.interner().applyRefType(int32, RefType::kPtr);
    EXPECT_TRUE(isViewValueType(ptr, reg.read(), reg.annotations()));
    const TypeId span = reg.registrar().defineRecord("DepViewSpan", Group::kStructs, {});
    reg.annotations().markDependentType(reg.read().store().desugaredTypeId(span));
    EXPECT_TRUE(isViewValueType(span, reg.read(), reg.annotations()));
}

} // namespace
} // namespace trust
