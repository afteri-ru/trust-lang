// test/unit/optimize/representation_test.cpp
// Факт «представление значения» (владелец — стадия `Optimize`): слот → представление,
// аксессоры `representationOf`/`specializationsOf`, единственная запись на слот ([fact.owner]). Тест не
// разыменовывает узлы-ключи: таблица хранит только указатель и не владеет деревом.
#include "representation/table.hpp"
#include "ast/ast_nodes.hpp"
#include "utils/ice.hpp"
#include "gtest/gtest.h"

#include <utility>

namespace trust {
namespace {

TEST(RepresentationTable, MissingSlotHasNoRepresentation) {
    representation::RepresentationTable table;
    const auto* slot = reinterpret_cast<const AstNodeBase*>(0x1000);
    EXPECT_FALSE(table.representationOf(slot).has_value());
}

TEST(RepresentationTable, AddAndRead) {
    representation::RepresentationTable table;
    const auto* slot_a = reinterpret_cast<const AstNodeBase*>(0x1000);
    const auto* slot_b = reinterpret_cast<const AstNodeBase*>(0x1004);
    const TypeId rep_a = TypeId::fromRaw(1);
    const TypeId rep_b = TypeId::fromRaw(2);
    table.add(slot_a, rep_a);
    table.add(slot_b, rep_b);
    ASSERT_TRUE(table.representationOf(slot_a).has_value());
    ASSERT_TRUE(table.representationOf(slot_b).has_value());
    EXPECT_EQ(table.representationOf(slot_a).value(), rep_a);
    EXPECT_EQ(table.representationOf(slot_b).value(), rep_b);
}

// Единицы специализации — факт ФУНКЦИИ: хранятся один раз (на каноническом узле), прочие узлы
// адресуются к нему, поэтому два узла одной функции дают ОДИН объект факта (адрес совпадает).
TEST(RepresentationTable, SpecializationIsStoredOncePerFunction) {
    representation::RepresentationTable table;
    const auto* prototype = reinterpret_cast<const AstNodeBase*>(0x2000);
    const auto* definition = reinterpret_cast<const AstNodeBase*>(0x2004);
    representation::SpecializationUnit unit;
    unit.params.emplace_back(0, TypeId::fromRaw(3));
    table.addSpecialization(prototype, std::move(unit));
    table.aliasDeclaration(definition, prototype);

    const auto* units = table.specializationsOf(prototype);
    ASSERT_NE(units, nullptr);
    ASSERT_EQ(units->size(), 1u);
    ASSERT_EQ((*units)[0].params.size(), 1u);
    EXPECT_EQ((*units)[0].params[0].first, 0u);
    EXPECT_EQ((*units)[0].params[0].second, TypeId::fromRaw(3));
    ASSERT_NE((*units)[0].representationOf(0), nullptr);
    EXPECT_EQ(*(*units)[0].representationOf(0), TypeId::fromRaw(3));
    EXPECT_EQ((*units)[0].representationOf(1), nullptr);

    EXPECT_EQ(table.specializationsOf(definition), units); // тот же объект: копии факта нет ([fact.owner])
    EXPECT_EQ(table.specializationsOf(reinterpret_cast<const AstNodeBase*>(0x2008)), nullptr);
}

TEST(RepresentationTable, SiteUnitAddressesTheChosenSpecialization) {
    representation::RepresentationTable table;
    const auto* decl = reinterpret_cast<const AstNodeBase*>(0x2000);
    CallExpr first_call(ParserToken::Kind::CallExpr, AstNodePtr{});
    CallExpr second_call(ParserToken::Kind::CallExpr, AstNodePtr{});
    const TypeId rep = TypeId::fromRaw(7);

    representation::SpecializationUnit unit;
    unit.params.emplace_back(1, rep);
    table.addSpecialization(decl, std::move(unit));
    table.addSiteUnit(first_call, decl, 0);

    const representation::SpecializationUnit* chosen = table.specializationUnitOf(first_call);
    ASSERT_NE(chosen, nullptr);
    ASSERT_NE(chosen->representationOf(1), nullptr);
    EXPECT_EQ(*chosen->representationOf(1), rep);
    EXPECT_EQ(chosen->representationOf(0), nullptr);
    // Другой сайт к единице не адресован: решение T1/T2 читает базовые записи.
    EXPECT_EQ(table.specializationUnitOf(second_call), nullptr);
}

// Копия/перемещение таблицы не оставляют внутренних ссылок: адресация сайта — пара
// (канонический узел, номер единицы), указателей в собственные контейнеры нет.
TEST(RepresentationTable, CopyAndMoveKeepTheFactReadable) {
    const auto* slot = reinterpret_cast<const AstNodeBase*>(0x3000);
    const auto* decl = reinterpret_cast<const AstNodeBase*>(0x4000);
    const TypeId rep = TypeId::fromRaw(9);
    CallExpr call(ParserToken::Kind::CallExpr, AstNodePtr{});

    representation::RepresentationTable table;
    table.add(slot, rep);
    representation::SpecializationUnit unit;
    unit.params.emplace_back(1, rep);
    table.addSpecialization(decl, std::move(unit));
    table.addSiteUnit(call, decl, 0);

    const representation::RepresentationTable copy = table;
    EXPECT_EQ(copy.representationOf(slot).value(), rep);
    ASSERT_NE(copy.specializationUnitOf(call), nullptr);
    EXPECT_EQ(*copy.specializationUnitOf(call)->representationOf(1), rep);

    const representation::RepresentationTable moved = std::move(copy);
    EXPECT_EQ(moved.representationOf(slot).value(), rep);
    ASSERT_NE(moved.specializationUnitOf(call), nullptr);
    EXPECT_EQ(*moved.specializationUnitOf(call)->representationOf(1), rep);
}

// Нарушения контракта записи — ICE в точке записи, а не тихое дублирование/маскировка ([diag.fail-closed]/[write-point-check]).
TEST(RepresentationTable, SpecializationsOnAliasedNodeIsContractViolation) {
    representation::RepresentationTable table;
    const auto* canonical = reinterpret_cast<const AstNodeBase*>(0x5000);
    const auto* node = reinterpret_cast<const AstNodeBase*>(0x5004);
    table.aliasDeclaration(node, canonical);
    representation::SpecializationUnit unit;
    unit.params.emplace_back(0, TypeId::fromRaw(1));
    EXPECT_THROW(table.addSpecialization(node, std::move(unit)), trust::ice::InternalCompilerError);
}

TEST(RepresentationTable, SelfAliasIsContractViolation) {
    representation::RepresentationTable table;
    const auto* decl = reinterpret_cast<const AstNodeBase*>(0x5004);
    EXPECT_THROW(table.aliasDeclaration(decl, decl), trust::ice::InternalCompilerError);
}

TEST(RepresentationTable, DuplicateAliasIsContractViolation) {
    representation::RepresentationTable table;
    const auto* canonical = reinterpret_cast<const AstNodeBase*>(0x5008);
    const auto* node = reinterpret_cast<const AstNodeBase*>(0x500c);
    table.aliasDeclaration(node, canonical);
    EXPECT_THROW(table.aliasDeclaration(node, canonical), trust::ice::InternalCompilerError);
}

// Контракт записи проверяется в точке записи ([write-point-check]): сайт адресуется только к СУЩЕСТВУЮЩЕЙ единице
// функции, а единицы обязаны быть записаны раньше адресации сайтов.
TEST(RepresentationTable, SiteUnitOrdinalOutOfRangeIsContractViolation) {
    representation::RepresentationTable table;
    const auto* decl = reinterpret_cast<const AstNodeBase*>(0x5010);
    CallExpr call(ParserToken::Kind::CallExpr, AstNodePtr{});
    representation::SpecializationUnit unit;
    unit.params.emplace_back(0, TypeId::fromRaw(3));
    table.addSpecialization(decl, std::move(unit));
    EXPECT_THROW(table.addSiteUnit(call, decl, 1), trust::ice::InternalCompilerError);
}

TEST(RepresentationTable, SiteUnitBeforeSpecializationIsContractViolation) {
    representation::RepresentationTable table;
    const auto* decl = reinterpret_cast<const AstNodeBase*>(0x5014);
    CallExpr call(ParserToken::Kind::CallExpr, AstNodePtr{});
    EXPECT_THROW(table.addSiteUnit(call, decl, 0), trust::ice::InternalCompilerError);
}

} // namespace
} // namespace trust
