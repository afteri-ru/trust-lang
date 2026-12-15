// test/unit/optimize/materialize_test.cpp
// Зона материализации (единственный писатель факта): базовые представления — на каждый узел функции,
// единицы специализации — ОДИН раз на функцию (адресация второго узла), специализированная позиция
// базовой записи не имеет. Адресация сайта — по вхождению вызова.
#include "optimize/analysis/materialize.hpp"
#include "ast/ast_nodes.hpp"
#include "ast/value_slots.hpp"
#include "optimize/analysis/inventory.hpp"
#include "support/function_group_test_access.hpp"
#include "gtest/gtest.h"

#include <cstddef>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

namespace trust {
namespace optimize {
namespace {

/// Функция с `arity` параметрами; тело не нужно (репрезентант задаётся явно).
std::unique_ptr<FuncDecl> makeFunction(std::size_t arity) {
    auto fn = std::make_unique<FuncDecl>("sink");
    fn->m_params.emplace();
    for (std::size_t i = 0; i < arity; ++i) {
        fn->m_params->push_back(std::make_shared<Parameter>("p" + std::to_string(i)));
    }
    return fn;
}

TEST(MaterializeGroup, BaseRepresentationsGoToEveryNodeAndUnitsOnce) {
    const auto prototype = makeFunction(2);
    const auto definition = makeFunction(2);
    FunctionGroup group;
    FunctionGroupTestAccess::setNodes(group, {prototype.get(), definition.get()});
    FunctionGroupTestAccess::setBody(group, definition.get());

    const TypeId concrete = TypeId::fromRaw(11);
    const TypeId specialized = TypeId::fromRaw(12);
    FunctionDecision decision;
    SlotDecision slot0;
    slot0.position = 0;
    slot0.kind = SlotDecision::Concrete{concrete};
    SlotDecision slot1;
    slot1.position = 1;
    slot1.kind = SlotDecision::Specialized{};
    decision.slots = {slot0, slot1};
    decision.units.push_back(DecisionUnit{.unit = representation::SpecializationUnit{.params = {{1, specialized}}}, .sites = {}});

    representation::RepresentationTable table;
    materializeGroup(group, decision, table);

    // Базовая запись — у каждого узла свой Parameter.
    EXPECT_EQ(table.representationOf(ast::parameterAt(*prototype, 0)).value(), concrete);
    EXPECT_EQ(table.representationOf(ast::parameterAt(*definition, 0)).value(), concrete);
    // Специализированная позиция базовой записи не имеет (единственный носитель — единица).
    EXPECT_FALSE(table.representationOf(ast::parameterAt(*prototype, 1)).has_value());
    EXPECT_FALSE(table.representationOf(ast::parameterAt(*definition, 1)).has_value());

    // Единицы — один объект факта на функцию: оба узла адресуют его.
    const auto* units = table.specializationsOf(prototype.get());
    ASSERT_NE(units, nullptr);
    ASSERT_EQ(units->size(), 1u);
    ASSERT_NE((*units)[0].representationOf(1), nullptr);
    EXPECT_EQ(*(*units)[0].representationOf(1), specialized);
    EXPECT_EQ(table.specializationsOf(definition.get()), units);
}

// Сайт вызова адресован к ВЫБРАННОЙ единице: цель приведения аргумента выводится из представления
// Цель приведения аргумента выводится из представления параметра в единице; отдельного факта цели нет.
TEST(MaterializeGroup, CallSiteIsAddressedToItsSpecializationUnit) {
    const auto fn = makeFunction(1);
    FunctionGroup group;
    FunctionGroupTestAccess::setNodes(group, {fn.get()});
    FunctionGroupTestAccess::setBody(group, fn.get());

    CallExpr call(ParserToken::Kind::CallExpr, AstNodePtr{});
    FunctionGroupTestAccess::usage(group).sites.push_back(&call);

    FunctionDecision decision;
    SlotDecision slot;
    slot.position = 0;
    slot.kind = SlotDecision::Specialized{};
    decision.slots = {slot};
    decision.units.push_back(DecisionUnit{.unit = representation::SpecializationUnit{.params = {{0, TypeId::fromRaw(12)}}}, .sites = {&call}});

    representation::RepresentationTable table;
    materializeGroup(group, decision, table);

    const auto* units = table.specializationsOf(fn.get());
    ASSERT_NE(units, nullptr);
    ASSERT_EQ(units->size(), 1u);
    const representation::SpecializationUnit* chosen = table.specializationUnitOf(call);
    ASSERT_NE(chosen, nullptr);
    EXPECT_EQ(chosen, &(*units)[0]);
    ASSERT_NE(chosen->representationOf(0), nullptr);
    EXPECT_EQ(*chosen->representationOf(0), TypeId::fromRaw(12));
    // Специализированная позиция базовой записи не имеет.
    EXPECT_FALSE(table.representationOf(ast::parameterAt(*fn, 0)).has_value());
}

// Решение T1/T2 (без единиц) — сайты к единицам не адресуются: кодоген читает базовые записи параметра.
TEST(MaterializeGroup, ConcreteDecisionWritesNoSiteUnit) {
    const auto fn = makeFunction(1);
    FunctionGroup group;
    FunctionGroupTestAccess::setNodes(group, {fn.get()});
    FunctionGroupTestAccess::setBody(group, fn.get());

    CallExpr call(ParserToken::Kind::CallExpr, AstNodePtr{});

    FunctionDecision decision;
    SlotDecision slot;
    slot.position = 0;
    slot.kind = SlotDecision::Concrete{TypeId::fromRaw(11)};
    decision.slots = {slot};

    representation::RepresentationTable table;
    materializeGroup(group, decision, table);

    EXPECT_EQ(table.representationOf(ast::parameterAt(*fn, 0)).value(), TypeId::fromRaw(11));
    EXPECT_EQ(table.specializationUnitOf(call), nullptr);
}

} // namespace
} // namespace optimize
} // namespace trust