// test/unit/types/template_subst_test.cpp
// Юнит-тесты вынесенных алгоритмов types: подстановка типовых параметров
// (types/subst/template_subst.hpp) и рендеринг C++-имени (types/registry/type_printer.hpp).

#include "support/cpp_facts_test_util.hpp"
#include "support/builtin_src_methods_test_util.hpp"
#include "session/context.hpp"
#include "types/registry/type_printer.hpp"
#include "transpiler/type/cpp_type_renderer.hpp"
#include "types/type_system.hpp"
#include "types/subst/template_subst.hpp"
#include "types/type_data.hpp"
#include "types/type_id.hpp"

#include "gtest/gtest.h"

#include <memory>
#include <string>
#include <vector>

namespace trust {
namespace {

class TypesAlgorithmsFixture : public ::testing::Test {
  protected:
    Context m_ctx;
    std::unique_ptr<TypeSystem> m_types;
    TargetContract m_target;

    void SetUp() override {
        m_types = std::make_unique<TypeSystem>(m_ctx.diag(), m_ctx.opts());
        m_ctx.setTypes(m_types.get());
        test::installTargetFacts(m_ctx, m_target);
        // Зеркало `.src`-объявлений встроенных шаблонов (в т.ч. `<Elem, Alloc = allocator<Elem>>` строки).
        test::installBuiltinSrcMethods(*m_types);
    }
};

TEST_F(TypesAlgorithmsFixture, SubstituteTemplateParamInArray) {
    TypeSystem& reg = *m_types;
    const TypeId param = reg.interner().getOrCreateTemplateParamType("T");
    const TypeId i32 = reg.read().getType("Int32");
    const TypeId arr = reg.interner().getOrCreateVectorType(param);

    const TemplateBindings bindings{{param, false, {i32}}};
    EXPECT_EQ(substituteTemplateParams({reg.read(), reg.interner()}, bindings, arr), reg.interner().getOrCreateVectorType(i32));
}

TEST_F(TypesAlgorithmsFixture, PackInSinglePositionIsInvalid) {
    TypeSystem& reg = *m_types;
    const TypeId param = reg.interner().getOrCreateTemplateParamType("T");
    const TemplateBindings pack{{param, true, {reg.read().getType("Int32"), reg.read().getType("Int64")}}};

    EXPECT_EQ(substituteTemplateParams({reg.read(), reg.interner()}, pack, param), INVALID_TYPE_ID);
}

TEST_F(TypesAlgorithmsFixture, SubstituteTemplateArgListSplicesPack) {
    TypeSystem& reg = *m_types;
    const TypeId param = reg.interner().getOrCreateTemplateParamType("T");
    const TypeId i32 = reg.read().getType("Int32");
    const TypeId i64 = reg.read().getType("Int64");
    const TypeId expansion = reg.interner().getOrCreatePackExpansionType(param);
    const TemplateBindings pack{{param, true, {i32, i64}}};

    const std::vector<TypeId> spliced = substituteTemplateArgList({reg.read(), reg.interner()}, pack, expansion);
    ASSERT_EQ(spliced.size(), 2u);
    EXPECT_EQ(spliced[0], i32);
    EXPECT_EQ(spliced[1], i64);
}

TEST_F(TypesAlgorithmsFixture, InstantiateCallSignatureSubstitutesParam) {
    TypeSystem& reg = *m_types;
    const TypeId param = reg.interner().getOrCreateTemplateParamType("T");
    const TypeId i32 = reg.read().getType("Int32");
    const TypeId declared = reg.interner().getOrCreateFunctionType(param, {param});
    const TemplateBindings bindings{{param, false, {i32}}};
    const std::vector<TypeId> argTypes{i32};

    const TypeId effective = instantiateCallSignature({reg.read(), reg.interner()}, declared, bindings, argTypes);
    ASSERT_NE(effective, INVALID_TYPE_ID);
    const auto* fd = reg.read().store().getTypeDataAs<FunctionTypeData>(effective);
    ASSERT_NE(fd, nullptr);
    EXPECT_EQ(fd->returnType, i32);
    ASSERT_EQ(fd->paramTypes.size(), 1u);
    EXPECT_EQ(fd->paramTypes[0], i32);
}

TEST_F(TypesAlgorithmsFixture, StringElementParamSubstitutesToFamilyInstance) {
    TypeSystem& reg = *m_types;
    const TypeId param = reg.interner().getOrCreateTemplateParamType("T");
    const TypeId traitsTpl = reg.read().getType(type_category::CharTraits);
    const TypeId allocTpl = reg.read().getType(type_category::Allocator);
    const TypeId traitsParam = reg.interner().getOrCreateNativeTemplateType(traitsTpl, {param});
    const TypeId allocParam = reg.interner().getOrCreateNativeTemplateType(allocTpl, {param});
    const TypeId generic = reg.interner().getOrCreateNativeTemplateType(reg.read().getType("std::basic_string"), {param, traitsParam, allocParam});
    ASSERT_NE(generic, INVALID_TYPE_ID);
    // Незамещённый элемент — типовой параметр: Data=0 (сигнатура шаблона, не семейство).
    EXPECT_EQ(reg.read().store().stringFamilyOf(generic), 0u);

    const TypeId char8 = reg.read().getType("Char8");
    const TemplateBindings bindings{{param, false, {char8}}};
    EXPECT_EQ(substituteTemplateParams({reg.read(), reg.interner()}, bindings, generic), reg.read().getType("std::u8string"));
}

TEST_F(TypesAlgorithmsFixture, StringFamilyIdentityIgnoresElementAlias) {
    TypeSystem& reg = *m_types;
    // Алиас элемента не создаёт второе семейство: владелец интернирования канонизирует элемент
    // ([fact.single-derivation]), иначе `basic_string<Alias>` и `basic_string<Char>` имели бы один код семейства, но разные TypeId.
    const TypeId alias = reg.registrar().registerType("MyChar", reg.read().getType("Char"));
    ASSERT_NE(alias, INVALID_TYPE_ID);
    const TypeId charId = reg.read().getType("Char");
    const TypeId traitsChar = reg.interner().getOrCreateNativeTemplateType(reg.read().getType(type_category::CharTraits), {charId});
    const TypeId allocChar = reg.interner().getOrCreateNativeTemplateType(reg.read().getType(type_category::Allocator), {charId});
    EXPECT_EQ(reg.interner().getOrCreateNativeTemplateType(reg.read().getType("std::basic_string"), {alias, traitsChar, allocChar}),
              reg.read().getType("std::string"));
}

TEST_F(TypesAlgorithmsFixture, SubstituteIntoMemberPointerIsFailClosed) {
    // Указатель на член не имеет реконструктора подстановки: затронутый параметр даёт явный
    // INVALID (fail-closed, [diag.fail-closed]), а не тихий пропуск подстановки в значение.
    TypeSystem& reg = *m_types;
    const TypeId i32 = reg.read().getType("Int32");
    const TypeId t = reg.interner().getOrCreateTemplateParamType("T");
    const TypeId memberPtr = reg.interner().getOrCreateMemberPointerType(t, t);
    const TemplateBindings bindings{{t, false, {i32}}};
    EXPECT_EQ(substituteTemplateParams({reg.read(), reg.interner()}, bindings, memberPtr), INVALID_TYPE_ID);
}

TEST_F(TypesAlgorithmsFixture, RenderBuiltinCppName) {
    TypeSystem& reg = *m_types;
    const auto name = CppTypeRenderer(reg.read(), test::cppFactsViewOf(m_ctx)).render(reg.read().getType("Int32"));
    ASSERT_TRUE(name.has_value());
    EXPECT_EQ(*name, "int32_t");
}

TEST_F(TypesAlgorithmsFixture, RenderUserAliasKeepsTrustName) {
    TypeSystem& reg = *m_types;
    const TypeId alias = reg.registrar().registerType("MyInt", reg.read().getType("Int32"));
    ASSERT_NE(alias, INVALID_TYPE_ID);
    const auto name = CppTypeRenderer(reg.read(), test::cppFactsViewOf(m_ctx)).render(alias);
    ASSERT_TRUE(name.has_value());
    EXPECT_EQ(*name, "MyInt");
}

TEST_F(TypesAlgorithmsFixture, RenderFunctionType) {
    TypeSystem& reg = *m_types;
    const TypeId i32 = reg.read().getType("Int32");
    const TypeId fn = reg.interner().getOrCreateFunctionType(i32, {i32});
    const auto name = CppTypeRenderer(reg.read(), test::cppFactsViewOf(m_ctx)).render(fn);
    ASSERT_TRUE(name.has_value());
    EXPECT_EQ(*name, "std::function<int32_t(int32_t)>");
}

TEST_F(TypesAlgorithmsFixture, RenderAbsentTypeHasNoCppName) {
    TypeSystem& reg = *m_types;
    const auto name = CppTypeRenderer(reg.read(), test::cppFactsViewOf(m_ctx)).render(INVALID_TYPE_ID);
    EXPECT_FALSE(name.has_value());
}

TEST_F(TypesAlgorithmsFixture, LowConstTemplateArgHasDistinctIdentity) {
    // `const T` как типовой аргумент — отдельная identity (C++ `std::pair<const K,V>`): низкоуровневый
    // const несёт бит 26 в TypeKind, но не переживает десугаринг алиаса без переноса на канон.
    TypeSystem& reg = *m_types;
    const TypeId i32 = reg.read().getType("Int32");
    const TypeId constI32 = withLowConst(i32);
    EXPECT_TRUE(isLowConstValueType(constI32));
    EXPECT_FALSE(isLowConstValueType(i32));
    EXPECT_NE(constI32, i32);
    EXPECT_EQ(withoutLowConst(constI32), i32);
    EXPECT_EQ(reg.read().store().desugaredTypeId(constI32), constI32);
    // Алиас (`Byte` → UInt8): десугаринг сохраняет low-level const на каноническом типе.
    const TypeId byteId = reg.read().getType("Byte");
    ASSERT_NE(byteId, INVALID_TYPE_ID);
    const TypeId constByte = withLowConst(byteId);
    EXPECT_EQ(reg.read().store().desugaredTypeId(constByte), withLowConst(reg.read().store().desugaredTypeId(byteId)));
}

TEST_F(TypesAlgorithmsFixture, SubstituteParameterInsideLowConstArg) {
    // Подстановка параметра в `const T` сохраняет const (аргумент `std::pair<:K^,:V>` под `K:=Int32`).
    TypeSystem& reg = *m_types;
    const TypeId param = reg.interner().getOrCreateTemplateParamType("T");
    const TypeId i32 = reg.read().getType("Int32");
    const TypeId constParam = withLowConst(param);
    const TemplateBindings bindings{{param, false, {i32}}};
    EXPECT_EQ(substituteTemplateParams({reg.read(), reg.interner()}, bindings, constParam), withLowConst(i32));
}

TEST_F(TypesAlgorithmsFixture, RenderLowConstValueType) {
    TypeSystem& reg = *m_types;
    const TypeId i32 = reg.read().getType("Int32");
    const auto name = CppTypeRenderer(reg.read(), test::cppFactsViewOf(m_ctx)).render(withLowConst(i32));
    ASSERT_TRUE(name.has_value());
    EXPECT_EQ(*name, "const int32_t");
}

} // namespace
} // namespace trust
