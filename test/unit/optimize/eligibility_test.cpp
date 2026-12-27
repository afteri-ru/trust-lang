// test/unit/optimize/eligibility_test.cpp
// Зона допуска (одна): `admitDeclaration` (декларация/тело) + `admitUsage` (факты использования).
// Позиция вне набора кандидатов — не решение стадии; причина не хранится ([write-point-check]), проверяется
// ОТСУТСТВИЕМ допуска/кандидата.
#include "optimize/analysis/eligibility.hpp"
#include "ast/declaration_ids.hpp"
#include "attrs/attr_pool.hpp"
#include "ast/ast_nodes.hpp"
#include "ast/value_slots.hpp"
#include "optimize/analysis/inventory.hpp"
#include "session/context.hpp"
#include "support/function_group_test_access.hpp"
#include "types/type_data.hpp"
#include "types/names/type_names.hpp"
#include "types/type_read.hpp"
#include "types/type_system.hpp"
#include "gtest/gtest.h"

#include <cstddef>
#include <memory>
#include <set>
#include <string>
#include <unordered_set>
#include <vector>

namespace trust {
namespace optimize {
namespace {

class EligibilityFixture : public ::testing::Test {
  protected:
    void SetUp() override {
        m_types = std::make_unique<TypeSystem>(m_ctx.diag(), m_ctx.opts());
        m_ctx.setTypes(m_types.get());
    }

    /// Функция с `arity` нетипизированными параметрами и (по умолчанию) пустым телом.
    static std::shared_ptr<FuncDecl> makeFunction(std::size_t arity, bool withBody = true) {
        auto fn = std::make_shared<FuncDecl>("sink");
        fn->m_params.emplace();
        for (std::size_t i = 0; i < arity; ++i) {
            fn->m_params->push_back(std::make_shared<Parameter>("p" + std::to_string(i)));
        }
        if (withBody) {
            fn->m_definition = Definition::fromBody({});
        }
        return fn;
    }

    /// Каноническая сигнатура с `arity` нетипизированными (INVALID) позициями.
    [[nodiscard]] const FunctionTypeData* untypedSignature(std::size_t arity, TypeId variadic = INVALID_TYPE_ID) const {
        const TypeId voidType = m_types->read().getType(type::Void);
        const TypeId id = m_types->interner().getOrCreateFunctionType(voidType, std::vector<TypeId>(arity, INVALID_TYPE_ID), variadic);
        const TypeReadModel& reg = m_types->read();
        return reg.store().getTypeDataAs<FunctionTypeData>(reg.store().desugaredTypeId(id));
    }

    [[nodiscard]] FunctionGroup group(FuncDecl& fn, const FunctionTypeData* signature) const {
        FunctionGroup result;
        FunctionGroupTestAccess::setNodes(result, {&fn});
        FunctionGroupTestAccess::setBody(result, fn.hasBody() ? &fn : nullptr);
        FunctionGroupTestAccess::setSignature(result, signature);
        return result;
    }

    [[nodiscard]] const Parameter* param(const FuncDecl& fn, std::size_t position) const { return ast::parameterAt(fn, position); }

    void admitDeclaration(FunctionGroup& facts) { optimize::admitDeclaration(facts, m_attrs, /*publishedDecls=*/nullptr, m_ctx.diag(), m_ctx.opts()); }

    void admitUsage(FunctionGroup& facts, const std::unordered_set<const AstNodeBase*>& referenced) {
        optimize::admitUsage(facts, referenced, m_ctx.diag(), m_ctx.opts());
    }

    Context m_ctx;
    std::unique_ptr<TypeSystem> m_types;
    AttrPool m_attrs;
};

TEST_F(EligibilityFixture, UntypedParametersAreCandidatesAndAdmitted) {
    auto fn = makeFunction(2);
    FunctionGroup facts = group(*fn, untypedSignature(2));
    admitDeclaration(facts);

    EXPECT_TRUE(facts.isAdmitted());
    EXPECT_EQ(facts.candidatePositions(), (std::vector<std::size_t>{0, 1}));
}

TEST_F(EligibilityFixture, OperatorIsNotAdmitted) {
    auto fn = makeFunction(1);
    fn->m_isOperator = true;
    FunctionGroup facts = group(*fn, untypedSignature(1));
    admitDeclaration(facts);

    EXPECT_FALSE(facts.isAdmitted());
}

TEST_F(EligibilityFixture, TemplateIsNotAdmitted) {
    auto fn = makeFunction(1);
    fn->m_templateParams.emplace();
    FunctionGroup facts = group(*fn, untypedSignature(1));
    admitDeclaration(facts);

    EXPECT_FALSE(facts.isAdmitted());
}

TEST_F(EligibilityFixture, NoBodyIsNotAdmitted) {
    auto fn = makeFunction(1, /*withBody=*/false);
    FunctionGroup facts = group(*fn, untypedSignature(1));
    admitDeclaration(facts);

    EXPECT_FALSE(facts.isAdmitted());
}

TEST_F(EligibilityFixture, PackShapeIsNotAdmitted) {
    auto fn = makeFunction(1);
    const TypeId i32 = m_types->read().getType(type::Int32);
    FunctionGroup facts = group(*fn, untypedSignature(1, /*variadic=*/i32));
    admitDeclaration(facts);

    EXPECT_FALSE(facts.isAdmitted());
}

TEST_F(EligibilityFixture, UnnamedParameterIsNotAdmitted) {
    auto fn = makeFunction(1);
    fn->m_params->clear();
    fn->m_params->push_back(std::make_shared<Parameter>(std::string{}));
    FunctionGroup facts = group(*fn, untypedSignature(1));
    admitDeclaration(facts);

    EXPECT_FALSE(facts.isAdmitted());
}

TEST_F(EligibilityFixture, ObservedPositionLeavesTheCandidateSet) {
    auto fn = makeFunction(2);
    FunctionGroup facts = group(*fn, untypedSignature(2));
    admitDeclaration(facts);
    ASSERT_TRUE(facts.isAdmitted());

    admitUsage(facts, {param(*fn, 0)});
    EXPECT_TRUE(facts.isAdmitted());
    EXPECT_EQ(facts.candidatePositions(), (std::vector<std::size_t>{1}));
}

TEST_F(EligibilityFixture, DefaultValueLeavesTheCandidateSet) {
    auto fn = makeFunction(1);
    (*fn->m_params)[0] = std::make_shared<Parameter>(std::string{"p0"}, nullptr, std::make_shared<Literal>(ParserToken::Kind::IntLiteral, "1"));
    FunctionGroup facts = group(*fn, untypedSignature(1));
    admitDeclaration(facts);
    ASSERT_TRUE(facts.isAdmitted());

    admitUsage(facts, {});
    EXPECT_TRUE(facts.isAdmitted());
    EXPECT_TRUE(facts.candidatePositions().empty());
}

TEST_F(EligibilityFixture, AllPositionsObservedKeepsGroupAdmitted) {
    auto fn = makeFunction(2);
    FunctionGroup facts = group(*fn, untypedSignature(2));
    admitDeclaration(facts);
    ASSERT_TRUE(facts.isAdmitted());

    admitUsage(facts, {param(*fn, 0), param(*fn, 1)});
    EXPECT_TRUE(facts.isAdmitted());
    EXPECT_TRUE(facts.candidatePositions().empty());
}

TEST_F(EligibilityFixture, OpaqueCppBodyIsNotAdmitted) {
    auto fn = makeFunction(1);
    fn->m_definition = Definition::fromBody({std::make_shared<Literal>(ParserToken::Kind::EmbedExpr, "x")});
    FunctionGroup facts = group(*fn, untypedSignature(1));
    admitDeclaration(facts);
    ASSERT_TRUE(facts.isAdmitted());

    // Непрозрачность тела — предикат (`bodyHasCppEmbed`), вычисляемый в точке политики.
    admitUsage(facts, {});
    EXPECT_FALSE(facts.isAdmitted());
}

TEST_F(EligibilityFixture, IndirectUseIsNotAdmitted) {
    auto fn = makeFunction(1);
    FunctionGroup facts = group(*fn, untypedSignature(1));
    admitDeclaration(facts);
    ASSERT_TRUE(facts.isAdmitted());

    FunctionGroupTestAccess::usage(facts).firstValueUse = fn.get();
    admitUsage(facts, {});
    EXPECT_FALSE(facts.isAdmitted());
}

// Публикуемое заголовком модуля объявление — внешний контракт: специализация к нему не применяется.
// Множество публикаций приходит от конвейера (владелец — `module_loader`); здесь оно подаётся
// напрямую, чтобы зона проверялась без режима header-эмиссии главного юнита.
TEST_F(EligibilityFixture, PublishedDeclarationIsNotAdmitted) {
    auto fn = makeFunction(1);
    assignDeclarationIds({fn}, "test", nullptr);
    ASSERT_TRUE(fn->declId().isValid());
    const std::set<DeclId> published{fn->declId()};

    FunctionGroup facts = group(*fn, untypedSignature(1));
    optimize::admitDeclaration(facts, m_attrs, &published, m_ctx.diag(), m_ctx.opts());

    EXPECT_FALSE(facts.isAdmitted());
}

// Причины отказа — данные ОДНОГО списка (`INELIGIBILITY_LIST`): у каждой (кроме kNone) есть текст.
TEST(IneligibilityReason, EveryNonNoneReasonHasText) {
    const std::vector<Ineligibility> reasons{
        Ineligibility::kExternalAbi, Ineligibility::kInterfacePublished, Ineligibility::kOperator,         Ineligibility::kTemplate,
        Ineligibility::kPackShape,   Ineligibility::kNoDefinition,       Ineligibility::kUnnamedParameter, Ineligibility::kOpaqueCppBody,
    };
    for (const Ineligibility reason : reasons) {
        EXPECT_FALSE(ineligibilityReason(reason).empty());
    }
}

} // namespace
} // namespace optimize
} // namespace trust