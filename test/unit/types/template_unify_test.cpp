// test/unit/types/template_unify_test.cpp
// Унификация типовых параметров: единый исчерпывающий обход TypeData (type_traversal.hpp).
// Регрессия: Tensor<T> и ref-поля (deleter/policy/impl) обязаны участвовать в выводе T.

#include "support/cpp_facts_test_util.hpp"
#include "types/type_system.hpp"
#include "types/call.hpp"
#include "types/names.hpp"
#include "session/context.hpp"
#include "gtest/gtest.h"

#include <memory>
#include <vector>

namespace trust {
namespace {

class TemplateUnifyFixture : public ::testing::Test {
  protected:
    void SetUp() override {
        m_types = std::make_unique<TypeSystem>(m_ctx.diag(), m_ctx.opts());
        m_ctx.setTypes(m_types.get());
        test::installTargetFacts(m_ctx, m_target);
    }
    Context m_ctx;
    std::unique_ptr<TypeSystem> m_types;
    TargetContract m_target;
};

TEST_F(TemplateUnifyFixture, TensorElementDeducesTemplateParam) {
    TypeSystem& reg = *m_types;
    const TypeId i32 = reg.read().getType(type::Int32);
    const TypeId t = reg.interner().getOrCreateTemplateParamType("T");
    const TypeId tensorT = reg.interner().getOrCreateTensorType(t, {2, 3}, /*sparse=*/false);
    const TypeId tensorI32 = reg.interner().getOrCreateTensorType(i32, {2, 3}, /*sparse=*/false);

    TemplateDeduction ded;
    ASSERT_TRUE(unifyTemplateType(reg, tensorT, tensorI32, ded));
    ASSERT_TRUE(ded.hasBinding(t));
    EXPECT_EQ(ded.bindings.front().types.front(), i32);
}

TEST_F(TemplateUnifyFixture, TensorShapeOrStorageMismatchIsNotMatch) {
    TypeSystem& reg = *m_types;
    const TypeId i32 = reg.read().getType(type::Int32);
    const TypeId t = reg.interner().getOrCreateTemplateParamType("T");
    const TypeId tensorT = reg.interner().getOrCreateTensorType(t, {2, 3}, false);
    const TypeId otherShape = reg.interner().getOrCreateTensorType(i32, {2, 4}, false);
    const TypeId sparse = reg.interner().getOrCreateTensorType(i32, {2, 3}, true);

    TemplateDeduction dedShape;
    EXPECT_FALSE(unifyTemplateType(reg, tensorT, otherShape, dedShape));
    EXPECT_EQ(dedShape.status, TemplateDeduction::Status::NotMatch);

    TemplateDeduction dedSparse;
    EXPECT_FALSE(unifyTemplateType(reg, tensorT, sparse, dedSparse));
    EXPECT_EQ(dedSparse.status, TemplateDeduction::Status::NotMatch);
}

TEST_F(TemplateUnifyFixture, RefDeleterDeducesTemplateParam) {
    TypeSystem& reg = *m_types;
    const TypeId i32 = reg.read().getType(type::Int32);
    const TypeId i64 = reg.read().getType(type::Int64);
    const TypeId t = reg.interner().getOrCreateTemplateParamType("T");
    const TypeId d = reg.interner().getOrCreateTemplateParamType("D");
    const TypeId uniqueT = reg.interner().getOrCreateRefType(RefType::kUnique, t, d);
    const TypeId uniqueI = reg.interner().getOrCreateRefType(RefType::kUnique, i32, i64);

    TemplateDeduction ded;
    ASSERT_TRUE(unifyTemplateType(reg, uniqueT, uniqueI, ded));
    ASSERT_TRUE(ded.hasBinding(t));
    ASSERT_TRUE(ded.hasBinding(d));
    EXPECT_EQ(ded.bindings[0].types.front(), i32);
    EXPECT_EQ(ded.bindings[1].types.front(), i64);
}

TEST_F(TemplateUnifyFixture, RefFastPathAndStructuralNodeAreEquivalent) {
    TypeSystem& reg = *m_types;
    const TypeId i32 = reg.read().getType(type::Int32);
    const TypeId t = reg.interner().getOrCreateTemplateParamType("T");
    // Fast-path ref-бит (без RefTypeData) против структурного узла с INVALID aux-полями:
    // один и тот же C++-тип, вывод T не должен ломаться на отсутствии данных.
    const TypeId fast = reg.interner().applyRefType(t, RefType::kShared);
    const TypeId node = reg.interner().getOrCreateRefType(RefType::kShared, i32);

    TemplateDeduction ded;
    ASSERT_TRUE(unifyTemplateType(reg, fast, node, ded));
    ASSERT_TRUE(ded.hasBinding(t));
    EXPECT_EQ(ded.bindings.front().types.front(), i32);
}

TEST_F(TemplateUnifyFixture, CollectTraversesRefPointeeNotTheRefItself) {
    TypeSystem& reg = *m_types;
    const TypeId t = reg.interner().getOrCreateTemplateParamType("T");
    const TypeId sharedT = reg.interner().applyRefType(t, RefType::kShared);
    std::vector<TypeId> params;
    collectTemplateParams(reg, sharedT, params);
    ASSERT_EQ(params.size(), 1u);
    EXPECT_EQ(params.front(), t);
}

TEST_F(TemplateUnifyFixture, CollectTraversesTensorInsideSignature) {
    TypeSystem& reg = *m_types;
    const TypeId i32 = reg.read().getType(type::Int32);
    const TypeId t = reg.interner().getOrCreateTemplateParamType("T");
    const TypeId tensorT = reg.interner().getOrCreateTensorType(t, {4}, false);
    const TypeId sig = reg.interner().getOrCreateFunctionType(i32, {tensorT});

    std::vector<TypeId> params;
    collectTemplateParams(reg, sig, params);
    ASSERT_EQ(params.size(), 1u);
    EXPECT_EQ(params.front(), t);
}

TEST_F(TemplateUnifyFixture, CollectTraversesMemberPointer) {
    // Указатель на член больше не обрабатывается отдельным спецcase: обход обязан дать тот же
    // результат через единый forEachTypeChild (класс-владелец и тип члена — type-дети).
    TypeSystem& reg = *m_types;
    const TypeId i32 = reg.read().getType(type::Int32);
    const TypeId t = reg.interner().getOrCreateTemplateParamType("T");
    const TypeId memberPtr = reg.interner().getOrCreateMemberPointerType(t, i32);

    std::vector<TypeId> params;
    collectTemplateParams(reg, memberPtr, params);
    ASSERT_EQ(params.size(), 1u);
    EXPECT_EQ(params.front(), t);
}

TEST_F(TemplateUnifyFixture, ReturnOnlyParamIsDeducedFromExpectedReturn) {
    TypeSystem& reg = *m_types;
    const TypeId i32 = reg.read().getType(type::Int32);
    const TypeId t = reg.interner().getOrCreateTemplateParamType("T");
    const TypeId sig = reg.interner().getOrCreateFunctionType(t, {});

    TemplateDeduction ded;
    ASSERT_TRUE(unifyTemplateSignature(reg, sig, {}, ded, i32));
    ASSERT_TRUE(ded.hasBinding(t));
    EXPECT_EQ(ded.boundType(t), i32);
    EXPECT_TRUE(ded.isTargetBound(t));
}

TEST_F(TemplateUnifyFixture, ExpectedReturnDeducesNestedReturnParameter) {
    TypeSystem& reg = *m_types;
    const TypeId i32 = reg.read().getType(type::Int32);
    const TypeId i64 = reg.read().getType(type::Int64);
    const TypeId t = reg.interner().getOrCreateTemplateParamType("T");
    const TypeId tpl = test::registerNativeTemplateFacts(reg, m_target, "BoxTpl", "trust::Box", {});
    const TypeId boxT = reg.interner().getOrCreateNativeTemplateType(tpl, {t});
    const TypeId boxI64 = reg.interner().getOrCreateNativeTemplateType(tpl, {i64});
    const TypeId sig = reg.interner().getOrCreateFunctionType(boxT, {});

    TemplateDeduction ded;
    ASSERT_TRUE(unifyTemplateSignature(reg, sig, {}, ded, boxI64));
    ASSERT_TRUE(ded.hasBinding(t));
    EXPECT_EQ(ded.boundType(t), i64);
    (void)i32;
}

TEST_F(TemplateUnifyFixture, ExpectedTargetShapeMismatchGivesNoBindings) {
    TypeSystem& reg = *m_types;
    const TypeId i32 = reg.read().getType(type::Int32);
    const TypeId t = reg.interner().getOrCreateTemplateParamType("T");
    const TypeId tpl = test::registerNativeTemplateFacts(reg, m_target, "BoxTpl2", "trust::Box2", {});
    const TypeId boxT = reg.interner().getOrCreateNativeTemplateType(tpl, {t});
    const TypeId sig = reg.interner().getOrCreateFunctionType(boxT, {});

    TemplateDeduction ded;
    EXPECT_FALSE(unifyTemplateSignature(reg, sig, {}, ded, i32));
    EXPECT_EQ(ded.status, TemplateDeduction::Status::Unbound);
    EXPECT_FALSE(ded.hasBinding(t));
}

TEST_F(TemplateUnifyFixture, TargetBoundBareParamIsCheckedByConversion) {
    TypeSystem& reg = *m_types;
    const TypeId i32 = reg.read().getType(type::Int32);
    const TypeId i64 = reg.read().getType(type::Int64);
    const TypeId str = reg.read().getType(type::String);
    const TypeId t = reg.interner().getOrCreateTemplateParamType("T");
    const TypeId sig = reg.interner().getOrCreateFunctionType(t, {t});

    // Расширение Int32 → Int64 допустимо: и параметр, и возврат связываются целью Int64.
    {
        TemplateDeduction ded;
        const std::vector<TypeId> args{i32};
        ASSERT_TRUE(unifyTemplateSignature(reg, sig, args, ded, i64));
        EXPECT_EQ(ded.boundType(t), i64);
        EXPECT_TRUE(ded.isTargetBound(t));
    }
    // Нежизнеспособная конверсия std::string → Int64 — кандидат не подходит (NotMatch).
    {
        TemplateDeduction ded;
        const std::vector<TypeId> args{str};
        EXPECT_FALSE(unifyTemplateSignature(reg, sig, args, ded, i64));
        EXPECT_EQ(ded.status, TemplateDeduction::Status::NotMatch);
    }
}

TEST_F(TemplateUnifyFixture, TargetBoundParamInsideContainerRequiresEquality) {
    TypeSystem& reg = *m_types;
    const TypeId i32 = reg.read().getType(type::Int32);
    const TypeId i64 = reg.read().getType(type::Int64);
    const TypeId t = reg.interner().getOrCreateTemplateParamType("T");
    const TypeId tpl = test::registerNativeTemplateFacts(reg, m_target, "BoxTpl3", "trust::Box3", {});
    const TypeId boxT = reg.interner().getOrCreateNativeTemplateType(tpl, {t});
    const TypeId boxI32 = reg.interner().getOrCreateNativeTemplateType(tpl, {i32});
    const TypeId sig = reg.interner().getOrCreateFunctionType(t, {boxT});

    // Цель связывает T=Int64 (голый возврат), но параметр — Box<T>: контейнер инвариантен,
    // Box<Int32> несовместим с Box<Int64> → конфликт вывода (конверсии внутри типов нет).
    TemplateDeduction ded;
    const std::vector<TypeId> args{boxI32};
    EXPECT_FALSE(unifyTemplateSignature(reg, sig, args, ded, i64));
    EXPECT_EQ(ded.status, TemplateDeduction::Status::Conflict);
}

TEST_F(TemplateUnifyFixture, ExpectedReturnViolatingBoundIsBoundViolation) {
    TypeSystem& reg = *m_types;
    const TypeId i32 = reg.read().getType(type::Int32);
    const TypeId i8 = reg.read().getType(type::Int8);
    const TypeId onlyI8 = reg.interner().getOrCreateTypeSetType("", {{i8, {}}});
    const TypeId t = reg.interner().getOrCreateTemplateParamType("T", INVALID_TYPE_ID, /*depth=*/0, /*index=*/0, onlyI8);
    const TypeId sig = reg.interner().getOrCreateFunctionType(t, {});

    TemplateDeduction ded;
    EXPECT_FALSE(unifyTemplateSignature(reg, sig, {}, ded, i32));
    EXPECT_EQ(ded.status, TemplateDeduction::Status::BoundViolation);
    EXPECT_TRUE(reg.identity().sameSemanticType(ded.conflictingParam, t));
}

TEST_F(TemplateUnifyFixture, ExpectedReturnBindsToEnclosingTemplateParam) {
    TypeSystem& reg = *m_types;
    const TypeId t = reg.interner().getOrCreateTemplateParamType("T");
    const TypeId u = reg.interner().getOrCreateTemplateParamType("U");
    const TypeId sig = reg.interner().getOrCreateFunctionType(t, {});

    TemplateDeduction ded;
    ASSERT_TRUE(unifyTemplateSignature(reg, sig, {}, ded, u));
    ASSERT_TRUE(ded.hasBinding(t));
    EXPECT_TRUE(reg.identity().sameSemanticType(ded.boundType(t), u));
}

TEST_F(TemplateUnifyFixture, FunctionTargetDeducesParamsAndReturn) {
    TypeSystem& reg = *m_types;
    const TypeId i32 = reg.read().getType(type::Int32);
    const TypeId t = reg.interner().getOrCreateTemplateParamType("T");
    const TypeId declared = reg.interner().getOrCreateFunctionType(t, {t});
    const TypeId target = reg.interner().getOrCreateFunctionType(i32, {i32});

    TemplateDeduction ded;
    ASSERT_TRUE(deduceTemplateBindingsFromFunctionTarget(reg.read(), declared, target, ded));
    ASSERT_TRUE(ded.hasBinding(t));
    EXPECT_EQ(ded.boundType(t), i32);

    // Параметр только в возврате (`<T> make(): T`).
    const TypeId makeDeclared = reg.interner().getOrCreateFunctionType(t, {});
    const TypeId makeTarget = reg.interner().getOrCreateFunctionType(i32, {});
    TemplateDeduction returnOnly;
    ASSERT_TRUE(deduceTemplateBindingsFromFunctionTarget(reg.read(), makeDeclared, makeTarget, returnOnly));
    EXPECT_EQ(returnOnly.boundType(t), i32);
}

TEST_F(TemplateUnifyFixture, FunctionTargetBoundViolationAndPackNotDeduced) {
    TypeSystem& reg = *m_types;
    const TypeId i8 = reg.read().getType(type::Int8);
    const TypeId i32 = reg.read().getType(type::Int32);
    const TypeId onlyI8 = reg.interner().getOrCreateTypeSetType("", {{i8, {}}});
    const TypeId t = reg.interner().getOrCreateTemplateParamType("T", INVALID_TYPE_ID, 0, 0, onlyI8);
    const TypeId bounded = reg.interner().getOrCreateFunctionType(t, {t});
    const TypeId target = reg.interner().getOrCreateFunctionType(i32, {i32});

    TemplateDeduction ded;
    EXPECT_FALSE(deduceTemplateBindingsFromFunctionTarget(reg.read(), bounded, target, ded));
    EXPECT_EQ(ded.status, TemplateDeduction::Status::BoundViolation);

    // Типовой pack: целевая `:Function<...>` не выражает pack-слот → NotMatch (вывод невозможен).
    const TypeId packDeclared = reg.interner().getOrCreateFunctionType(i32, {}, INVALID_TYPE_ID, false, t, 1);
    const TypeId packTarget = reg.interner().getOrCreateFunctionType(i32, {i32, i32});
    TemplateDeduction packDed;
    EXPECT_FALSE(deduceTemplateBindingsFromFunctionTarget(reg.read(), packDeclared, packTarget, packDed));
    EXPECT_EQ(packDed.status, TemplateDeduction::Status::NotMatch);
}

} // namespace
} // namespace trust
