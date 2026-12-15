// test/unit/pipeline/module_order_test.cpp
// Топологический порядок модулей пакета: зависимость до зависимого, главный модуль последним,
// детерминизм при независимых модулях, цикл — ICE (fail-closed).

#include "pipeline/modules/module_order.hpp"
#include "utils/error.hpp"

#include "gtest/gtest.h"

#include <cstdint>
#include <vector>

namespace trust {
namespace {

TEST(ModuleOrderTest, DependenciesBeforeDependentsAndMainLast) {
    const std::vector<ModuleOrderNode> nodes{
        ModuleOrderNode{0, true, {1, 2}},
        ModuleOrderNode{1, false, {}},
        ModuleOrderNode{2, false, {1}},
    };
    EXPECT_EQ(topologicalModuleOrder(nodes), (std::vector<std::uint32_t>{1, 2, 0}));
}

TEST(ModuleOrderTest, IndependentModulesAreDeterministicByIndex) {
    const std::vector<ModuleOrderNode> nodes{
        ModuleOrderNode{2, false, {}},
        ModuleOrderNode{1, false, {}},
    };
    EXPECT_EQ(topologicalModuleOrder(nodes), (std::vector<std::uint32_t>{1, 2}));
}

TEST(ModuleOrderTest, MainIsLastAmongReadyModules) {
    const std::vector<ModuleOrderNode> nodes{
        ModuleOrderNode{0, true, {}},
        ModuleOrderNode{1, false, {}},
    };
    EXPECT_EQ(topologicalModuleOrder(nodes), (std::vector<std::uint32_t>{1, 0}));
}

TEST(ModuleOrderTest, ImportCycleIsFailClosed) {
    const std::vector<ModuleOrderNode> nodes{
        ModuleOrderNode{0, false, {1}},
        ModuleOrderNode{1, false, {0}},
    };
    EXPECT_THROW(topologicalModuleOrder(nodes), trust::ice::InternalCompilerError);
}

} // namespace
} // namespace trust
