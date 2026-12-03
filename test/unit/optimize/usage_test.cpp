// test/unit/optimize/usage_test.cpp
// Зона `usage` на РЕАЛЬНОМ конвейере (`AnalyzedHir`): сайты прямых вызовов, наблюдение параметра,
// escape (использование не в позиции callee). Непрозрачность тела — предикат `bodyHasCppEmbed`,
// который применяет `admitUsage` (хранимого факта нет). Зона только собирает факты: решения
// принимает `eligibility`, поэтому проверяется связка usage -> admission.
#include "optimize/analysis/binding.hpp"
#include "optimize/analysis/eligibility.hpp"
#include "optimize/analysis/inventory.hpp"
#include "optimize/analysis/usage.hpp"
#include "support/analyzed_hir_fixture.hpp"

#include "ast/ast_nodes.hpp"

#include <cstddef>
#include <optional>
#include <string_view>
#include <unordered_set>
#include <vector>

#include "gtest/gtest.h"

namespace trust {
namespace optimize {
namespace {

class UsageFixture : public ::testing::Test {
  protected:
    /// Полный проход зон: binding -> admitDeclaration -> usage -> admitUsage.
    [[nodiscard]] static FunctionBinding analyze(AnalyzedHir& analyzed) {
        Context& ctx = analyzed.context();
        FunctionBinding binding = collectBinding(analyzed.hir(), analyzed.semantics());
        for (std::size_t index = 0; index < binding.size(); ++index) {
            admitDeclaration(binding.at(index), ctx.attrs(), /*publishedDecls=*/nullptr, ctx.diag(), ctx.opts());
        }
        const std::unordered_set<const AstNodeBase*> referenced = collectUsage(analyzed.hir(), binding);
        for (std::size_t index = 0; index < binding.size(); ++index) {
            admitUsage(binding.at(index), referenced, ctx.diag(), ctx.opts());
        }
        return binding;
    }

    [[nodiscard]] static FunctionGroup& groupOf(const AnalyzedHir& analyzed, FunctionBinding& binding, std::string_view name) {
        const std::vector<const FuncDecl*> nodes = analyzed.functions(name);
        EXPECT(!nodes.empty() && "the fixture source must declare the function");
        const std::optional<std::size_t> index = binding.groupIndexOf(nodes.front());
        EXPECT(index.has_value() && "a free function must be bound to a group");
        return binding.at(*index);
    }
};

// Вызов — сайт; callee-идентификатор не является использованием функции как значения.
TEST_F(UsageFixture, DirectCallIsASiteAndCalleeIsNotAValueUse) {
    AnalyzedHir analyzed("f(x):Int32 := { @return 1; };\n"
                         "@main():Int32 := { @return f(1); };\n");
    ASSERT_EQ(analyzed.errorCount(), 0u) << analyzed.diagnostics();

    FunctionBinding binding = analyze(analyzed);
    FunctionGroup& fn = groupOf(analyzed, binding, "f");
    EXPECT_EQ(fn.usage().sites.size(), 1u);
    EXPECT_EQ(fn.usage().firstValueUse, nullptr);
    // Параметр не наблюдён в теле — кандидат остаётся.
    EXPECT_TRUE(fn.isAdmitted());
    EXPECT_EQ(fn.candidatePositions(), (std::vector<std::size_t>{0}));
}

// Наблюдение параметра в теле — факт использования, позиция выбывает из кандидатов.
TEST_F(UsageFixture, ObservedParameterLeavesCandidates) {
    AnalyzedHir analyzed("f(x):Int32 := { @return x; };\n"
                         "@main():Int32 := { @return f(1); };\n");
    ASSERT_EQ(analyzed.errorCount(), 0u) << analyzed.diagnostics();

    FunctionBinding binding = analyze(analyzed);
    const FunctionGroup& fn = groupOf(analyzed, binding, "f");
    EXPECT_TRUE(fn.isAdmitted());
    EXPECT_TRUE(fn.candidatePositions().empty());
}

// Функция, переданная как значение (адрес/захват/аргумент), не наблюдаема по сайтам вызова.
TEST_F(UsageFixture, FunctionPassedAsValueIsNotAdmitted) {
    AnalyzedHir analyzed("f(x):Int32 := { @return 1; };\n"
                         "apply(g):Int32 := { @return 1; };\n"
                         "@main():Int32 := { @return apply(f); };\n");
    ASSERT_EQ(analyzed.errorCount(), 0u) << analyzed.diagnostics();

    FunctionBinding binding = analyze(analyzed);
    const FunctionGroup& fn = groupOf(analyzed, binding, "f");
    EXPECT_NE(fn.usage().firstValueUse, nullptr);
    EXPECT_FALSE(fn.isAdmitted());
}

// C++-вставка в теле: имена внутри неё ненаблюдаемы — `admitUsage` вычисляет предикат в точке
// политики и отклоняет группу.
TEST_F(UsageFixture, OpaqueCppBodyIsDetectedAndRejectsTheGroup) {
    AnalyzedHir analyzed("f(x):Int32 := { {% return 1; %} };\n"
                         "@main():Int32 := { @return f(1); };\n");
    ASSERT_EQ(analyzed.errorCount(), 0u) << analyzed.diagnostics();

    FunctionBinding binding = analyze(analyzed);
    const FunctionGroup& fn = groupOf(analyzed, binding, "f");
    ASSERT_NE(fn.body(), nullptr);
    EXPECT_TRUE(bodyHasCppEmbed(*fn.body()));
    EXPECT_FALSE(fn.isAdmitted());
}

// Вызов через имя-алиас (`g :- f; g(1)`) наблюдается как сайт ЦЕЛИ: семантика нормализует
// `resolvedDecl` callee на цель (алиас собственной C++-функции не эмитит). Пропуск сайта здесь
// молча терял бы специализацию.
TEST_F(UsageFixture, CallThroughNameAliasObservesTheTargetSite) {
    AnalyzedHir analyzed("f(x):Int32 := { @return 1; };\n"
                         "g :- f;\n"
                         "@main():Int32 := { @return g(1); };\n");
    ASSERT_EQ(analyzed.errorCount(), 0u) << analyzed.diagnostics();

    FunctionBinding binding = analyze(analyzed);
    const FunctionGroup& fn = groupOf(analyzed, binding, "f");
    EXPECT_TRUE(fn.isAdmitted());
    EXPECT_EQ(fn.usage().sites.size(), 1u);
}

// `...` (Fill) материализует ОДИН узел вызова в нескольких позициях. Сайт — узел-вхождение,
// поэтому в факте он ОДИН: повторная запись нарушила бы контракт `addSiteUnit` (ровно одна запись).
TEST_F(UsageFixture, RepeatedCallNodeIsOneSite) {
    AnalyzedHir analyzed("f(x):Int32 := { @return 1; };\n"
                         "outer(a, b):Int32 := { @return 1; };\n"
                         "@main():Int32 := { @return outer(... f(1) ...); };\n");
    ASSERT_EQ(analyzed.errorCount(), 0u) << analyzed.diagnostics();

    FunctionBinding binding = analyze(analyzed);
    const FunctionGroup& fn = groupOf(analyzed, binding, "f");
    EXPECT_TRUE(fn.isAdmitted());
    EXPECT_EQ(fn.usage().sites.size(), 1u);
}

} // namespace
} // namespace optimize
} // namespace trust
