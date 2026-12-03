// test/unit/optimize/binding_test.cpp
// Зона «привязка объявлений» (`optimize/analysis/binding`): ОДНА функция — forward + определение,
// РАЗНЫЕ функции — перегрузки/одноимённые в разных областях. Alias/лямбда/метод/делегат собственной
// C++-функции не эмитят и в привязку не входят.
//
// Тесты используют реальный конвейер (`AnalyzedHir`): `collectBinding` читает канонические
// сигнатуры и `DeclId` с узлов HIR, которые материализует семантика.
#include "optimize/analysis/binding.hpp"
#include "support/analyzed_hir_fixture.hpp"

#include "ast/ast_nodes.hpp"

#include <cstddef>
#include <string>
#include <vector>

#include "gtest/gtest.h"

namespace trust {
namespace optimize {
namespace {

class BindingFixture : public ::testing::Test {
  protected:
    [[nodiscard]] static FunctionBinding bind(const AnalyzedHir& analyzed) { return collectBinding(analyzed.hir(), analyzed.semantics()); }
};

TEST_F(BindingFixture, ForwardAndDefinitionFormOneGroup) {
    const AnalyzedHir analyzed("f(x):Int32 := ...;\n"
                               "f(x):Int32 := { @return x; };\n");
    ASSERT_EQ(analyzed.errorCount(), 0u) << analyzed.diagnostics();
    ASSERT_EQ(analyzed.functions("f").size(), 2u) << "fixture must keep both declaration nodes in HIR";

    const FunctionBinding binding = bind(analyzed);
    ASSERT_EQ(binding.size(), 1u);
    const FunctionGroup& group = binding.at(0);
    EXPECT_EQ(group.nodes().size(), 2u);
    ASSERT_NE(group.body(), nullptr) << "the definition node is the representative";
    for (const FuncDecl* node : analyzed.functions("f")) {
        ASSERT_TRUE(binding.groupIndexOf(node).has_value());
        EXPECT_EQ(*binding.groupIndexOf(node), 0u);
    }
}

TEST_F(BindingFixture, OverloadsBySignatureAreDifferentGroups) {
    const AnalyzedHir analyzed("f(x:Int32):Int32 := { @return x; };\n"
                               "f(x:Int64):Int64 := { @return x; };\n");
    ASSERT_EQ(analyzed.errorCount(), 0u) << analyzed.diagnostics();

    const FunctionBinding binding = bind(analyzed);
    ASSERT_EQ(binding.size(), 2u);
    const std::vector<const FuncDecl*> nodes = analyzed.functions("f");
    ASSERT_EQ(nodes.size(), 2u);
    ASSERT_TRUE(binding.groupIndexOf(nodes[0]).has_value());
    ASSERT_TRUE(binding.groupIndexOf(nodes[1]).has_value());
    EXPECT_NE(*binding.groupIndexOf(nodes[0]), *binding.groupIndexOf(nodes[1]));
}

TEST_F(BindingFixture, SameNameInDifferentNamespacesAreDifferentGroups) {
    const AnalyzedHir analyzed("ns1:: { f():Int32 := { @return 1; }; };\n"
                               "ns2:: { f():Int32 := { @return 2; }; };\n");
    ASSERT_EQ(analyzed.errorCount(), 0u) << analyzed.diagnostics();

    const FunctionBinding binding = bind(analyzed);
    ASSERT_EQ(binding.size(), 2u);
    const std::vector<const FuncDecl*> nodes = analyzed.functions("f");
    ASSERT_EQ(nodes.size(), 2u);
    EXPECT_NE(*binding.groupIndexOf(nodes[0]), *binding.groupIndexOf(nodes[1]));
}

TEST_F(BindingFixture, SameSignatureUnderDifferentNamesIsNotOneGroup) {
    const AnalyzedHir analyzed("f(x:Int32):Int32 := { @return x; };\n"
                               "g(x:Int32):Int32 := { @return x; };\n");
    ASSERT_EQ(analyzed.errorCount(), 0u) << analyzed.diagnostics();

    const FunctionBinding binding = bind(analyzed);
    EXPECT_EQ(binding.size(), 2u);
    EXPECT_NE(*binding.groupIndexOf(&analyzed.function("f")), *binding.groupIndexOf(&analyzed.function("g")));
}

TEST_F(BindingFixture, AliasesLambdasAndMethodsAreNotGroups) {
    const AnalyzedHir analyzed("f(x:Int32):Int32 := { @return x; };\n"
                               "g :- f;\n"
                               ":Point ::= :Struct{ x:Int32 := _; get():Int32 := { @return x; }; };\n"
                               "use():Int32 := {\n"
                               "    h := [](v:Int32):Int32 { @return v; };\n"
                               "    q : Point := Point(1);\n"
                               "    @return h(1) + q.get();\n"
                               "};\n");
    ASSERT_EQ(analyzed.errorCount(), 0u) << analyzed.diagnostics();

    const FunctionBinding binding = bind(analyzed);
    // Свободные функции с собственной C++-эмиссией: `f` и `use`.
    EXPECT_EQ(binding.size(), 2u);

    ASSERT_TRUE(binding.groupIndexOf(&analyzed.function("f")).has_value());
    ASSERT_TRUE(binding.groupIndexOf(&analyzed.function("use")).has_value());
    // Алиас имени — не функция привязки (вызовы нормализуются на цель).
    const std::vector<const FuncDecl*> aliases = analyzed.functions("g");
    ASSERT_EQ(aliases.size(), 1u);
    EXPECT_FALSE(binding.groupIndexOf(aliases.front()).has_value());
    // Метод типа: собственной top-level C++-функции у него нет.
    const std::vector<const FuncDecl*> methods = analyzed.functions("get");
    ASSERT_EQ(methods.size(), 1u);
    EXPECT_FALSE(binding.groupIndexOf(methods.front()).has_value());
    // Лямбда — значение, не свободная функция.
    const std::vector<const FuncDecl*> lambdas = analyzed.lambdas();
    ASSERT_EQ(lambdas.size(), 1u);
    EXPECT_FALSE(binding.groupIndexOf(lambdas.front()).has_value());
}

} // namespace
} // namespace optimize
} // namespace trust