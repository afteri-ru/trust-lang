// test/unit/optimize/decision_test.cpp
// Cost-model представления (зона `decision`): T1/T2/T3, `@[hot]`-специализация, `@[cold]`,
// отсутствие наблюдений. Замкнутость набора — единственный канонизатор владельца (`closedUnionOf`).
// Тип аргумента выводится проекцией узла (`argumentTypeAt`), поэтому тесты материализуют тип
// значения на узле так же, как это делает семантика.
#include "optimize/analysis/decision.hpp"
#include "ast/ast_nodes.hpp"
#include "runtime/trust/type_state.hpp"
#include "session/context.hpp"
#include "support/function_group_test_access.hpp"
#include "types/group.hpp"
#include "types/names/type_names.hpp"
#include "types/type_data.hpp"
#include "types/type_read.hpp"
#include "types/type_system.hpp"
#include "types/union_closure.hpp"
#include "types/typekind.hpp"
#include "types/visibility.hpp"
#include "gtest/gtest.h"

#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace trust {
namespace optimize {
namespace {

class DecisionFixture : public ::testing::Test {
  protected:
    void SetUp() override {
        m_types = std::make_unique<TypeSystem>(m_ctx.diag(), m_ctx.opts());
        m_ctx.setTypes(m_types.get());
        m_function = std::make_unique<FuncDecl>("sink");
        m_function->m_params.emplace();
        m_function->m_params->push_back(std::make_shared<ArgNode>("x"));
    }

    /// Материализованный тип значения (как у семантики на литерале).
    static std::shared_ptr<Literal> typedValue(TypeId type) {
        auto value = std::make_shared<Literal>(ParserToken::Kind::IntLiteral, "1");
        value->typeState = QualType::fromTypeId(type);
        return value;
    }

    /// Вызов с одним аргументом в позиции 0; тип аргумента — тип значения узла.
    static void setArgument(CallExpr& call, TypeId type) {
        call.m_args.emplace();
        call.m_args->push_back(std::make_shared<ArgNode>(std::string{}, nullptr, typedValue(type)));
    }

    /// Вызов с двумя аргументами (позиции 0 и 1).
    static void setTwoArguments(CallExpr& call, TypeId first, TypeId second) {
        call.m_args.emplace();
        call.m_args->push_back(std::make_shared<ArgNode>(std::string{}, nullptr, typedValue(first)));
        call.m_args->push_back(std::make_shared<ArgNode>(std::string{}, nullptr, typedValue(second)));
    }

    /// Группа: репрезентант, единственная нетипизированная позиция 0, заданные сайты.
    [[nodiscard]] FunctionGroup group(std::vector<const CallExpr*> sites) const {
        FunctionGroup result;
        FunctionGroupTestAccess::setNodes(result, {m_function.get()});
        FunctionGroupTestAccess::setBody(result, m_function.get());
        FunctionGroupTestAccess::setPolicy(result, {0}, /*admitted=*/true);
        FunctionGroupTestAccess::usage(result).sites = std::move(sites);
        return result;
    }

    FunctionDecision decide(const FunctionGroup& facts, bool hot, bool cold) {
        return decideRepresentation(*m_types, facts, FunctionHotness{.hot = hot, .cold = cold}, m_ctx.diag(), m_ctx.opts(), ReprLimit{ReprLevel::Any});
    }

    [[nodiscard]] TypeId typeOf(std::string_view name) const { return m_types->read().getType(name); }

    /// Объявленный record (иерархия строится базой; форма полей не нужна).
    [[nodiscard]] TypeId record(std::string_view name, std::vector<BaseClass> bases = {}) const {
        return m_types->registrar().defineRecord(name, Group::kStructs, {}, std::move(bases));
    }

    Context m_ctx;
    std::unique_ptr<TypeSystem> m_types;
    std::unique_ptr<FuncDecl> m_function;
};

TEST_F(DecisionFixture, SingleArgumentTypeGivesConcreteRepresentation) {
    const TypeId i32 = typeOf(type::Int32);
    CallExpr first(ParserToken::Kind::CallExpr, AstNodePtr{});
    CallExpr second(ParserToken::Kind::CallExpr, AstNodePtr{});
    setArgument(first, i32);
    setArgument(second, i32);
    const FunctionDecision decision = decide(group({&first, &second}), /*hot=*/false, /*cold=*/false);

    ASSERT_EQ(decision.slots.size(), 1u);
    const std::optional<TypeId> representation = decision.slots[0].representation();
    ASSERT_TRUE(representation.has_value());
    EXPECT_EQ(*representation, i32);
    EXPECT_FALSE(decision.slots[0].isSpecialized());
    EXPECT_TRUE(decision.units.empty());
}

TEST_F(DecisionFixture, IncomparableTypesGiveClosedSet) {
    CallExpr first(ParserToken::Kind::CallExpr, AstNodePtr{});
    CallExpr second(ParserToken::Kind::CallExpr, AstNodePtr{});
    setArgument(first, typeOf(type::Int32));
    setArgument(second, typeOf(type::StrChar));
    const FunctionDecision decision = decide(group({&first, &second}), false, false);

    ASSERT_EQ(decision.slots.size(), 1u);
    const std::optional<TypeId> representation = decision.slots[0].representation();
    ASSERT_TRUE(representation.has_value());
    EXPECT_TRUE(isTypeSetType(*representation, m_types->read()));
}

TEST_F(DecisionFixture, OpenArgumentTypeErasesThePosition) {
    CallExpr call(ParserToken::Kind::CallExpr, AstNodePtr{});
    setArgument(call, INVALID_TYPE_ID);
    const FunctionDecision decision = decide(group({&call}), false, false);

    ASSERT_EQ(decision.slots.size(), 1u);
    EXPECT_FALSE(decision.slots[0].representation().has_value());
    EXPECT_TRUE(decision.units.empty());
}

TEST_F(DecisionFixture, NoCallSitesErasesThePosition) {
    const FunctionDecision decision = decide(group({}), false, false);

    ASSERT_EQ(decision.slots.size(), 1u);
    EXPECT_FALSE(decision.slots[0].representation().has_value());
}

TEST_F(DecisionFixture, HotFunctionSpecializesPerSiteTuple) {
    CallExpr first(ParserToken::Kind::CallExpr, AstNodePtr{});
    CallExpr second(ParserToken::Kind::CallExpr, AstNodePtr{});
    setArgument(first, typeOf(type::Int32));
    setArgument(second, typeOf(type::StrChar));
    const FunctionGroup facts = group({&first, &second});
    const FunctionDecision decision = decide(facts, /*hot=*/true, /*cold=*/false);

    ASSERT_EQ(decision.slots.size(), 1u);
    EXPECT_TRUE(decision.slots[0].isSpecialized());
    EXPECT_FALSE(decision.slots[0].representation().has_value());
    ASSERT_EQ(decision.units.size(), 2u);
    ASSERT_EQ(decision.units[0].sites.size(), 1u);
    ASSERT_EQ(decision.units[1].sites.size(), 1u);
    EXPECT_EQ(decision.units[0].sites[0], &first);
    EXPECT_EQ(decision.units[1].sites[0], &second);
}

TEST_F(DecisionFixture, HotFunctionCollapsesEquivalentSiteTuples) {
    CallExpr first(ParserToken::Kind::CallExpr, AstNodePtr{});
    CallExpr second(ParserToken::Kind::CallExpr, AstNodePtr{});
    CallExpr third(ParserToken::Kind::CallExpr, AstNodePtr{});
    setArgument(first, typeOf(type::Int32));
    setArgument(second, typeOf(type::StrChar));
    setArgument(third, typeOf(type::Int32));
    const FunctionGroup facts = group({&first, &second, &third});
    const FunctionDecision decision = decide(facts, /*hot=*/true, /*cold=*/false);

    EXPECT_TRUE(decision.slots[0].isSpecialized());
    ASSERT_EQ(decision.units.size(), 2u);
    ASSERT_EQ(decision.units[0].sites.size(), 2u);
    ASSERT_EQ(decision.units[1].sites.size(), 1u);
    EXPECT_EQ(decision.units[0].sites[0], &first);
    EXPECT_EQ(decision.units[0].sites[1], &third);
    EXPECT_EQ(decision.units[1].sites[0], &second);
}

// `@[cold]` запрещает ТОЛЬКО специализацию: замкнутый набор несравнимых типов остаётся T2,
// единиц специализации нет (T1 при одном типе применяется всегда — см. lit `de_erase_cold_single`).
TEST_F(DecisionFixture, ColdFunctionKeepsClosedSetButNeverSpecializes) {
    CallExpr first(ParserToken::Kind::CallExpr, AstNodePtr{});
    CallExpr second(ParserToken::Kind::CallExpr, AstNodePtr{});
    setArgument(first, typeOf(type::Int32));
    setArgument(second, typeOf(type::StrChar));
    const FunctionDecision decision = decide(group({&first, &second}), /*hot=*/true, /*cold=*/true);

    ASSERT_EQ(decision.slots.size(), 1u);
    EXPECT_FALSE(decision.slots[0].isSpecialized());
    const std::optional<TypeId> representation = decision.slots[0].representation();
    ASSERT_TRUE(representation.has_value());
    EXPECT_TRUE(isTypeSetType(*representation, m_types->read()));
    EXPECT_TRUE(decision.units.empty());
}

// Иерархия записей: общее by-value представление срезало бы значение. Горячая функция
// специализируется ТОЧНЫМИ типами сайтов (перегрузка различима, срезки нет).
TEST_F(DecisionFixture, HotFunctionSpecializesRelatedRecordTypes) {
    const TypeId base = record("Base");
    const TypeId derived = record("Derived", {{base, Visibility::Public}});
    ASSERT_NE(base, INVALID_TYPE_ID);
    ASSERT_NE(derived, INVALID_TYPE_ID);

    CallExpr first(ParserToken::Kind::CallExpr, AstNodePtr{});
    CallExpr second(ParserToken::Kind::CallExpr, AstNodePtr{});
    setArgument(first, base);
    setArgument(second, derived);
    const FunctionDecision decision = decide(group({&first, &second}), /*hot=*/true, /*cold=*/false);

    ASSERT_EQ(decision.slots.size(), 1u);
    EXPECT_TRUE(decision.slots[0].isSpecialized());
    ASSERT_EQ(decision.units.size(), 2u);
    ASSERT_EQ(decision.units[0].unit.params.size(), 1u);
    ASSERT_EQ(decision.units[1].unit.params.size(), 1u);
    EXPECT_EQ(decision.units[0].unit.params[0].second, base);
    EXPECT_EQ(decision.units[1].unit.params[0].second, derived);
}

// Иерархия записей не имеет общего by-value представления (T1/T2 недоступны), а `@[cold]` запрещает
// специализацию → T3 без единиц (в отличие от `hot` + иерархия, где специализация точными типами).
TEST_F(DecisionFixture, ColdFunctionErasesRelatedRecordTypes) {
    const TypeId base = record("ColdBase");
    const TypeId derived = record("ColdDerived", {{base, Visibility::Public}});
    CallExpr first(ParserToken::Kind::CallExpr, AstNodePtr{});
    CallExpr second(ParserToken::Kind::CallExpr, AstNodePtr{});
    setArgument(first, base);
    setArgument(second, derived);
    const FunctionDecision decision = decide(group({&first, &second}), /*hot=*/true, /*cold=*/true);

    ASSERT_EQ(decision.slots.size(), 1u);
    EXPECT_FALSE(decision.slots[0].isSpecialized());
    EXPECT_FALSE(decision.slots[0].representation().has_value());
    EXPECT_TRUE(decision.units.empty());
}

// Не-hot неспециализируемая иерархия: и T1/T2, и специализация недоступны → T3.
TEST_F(DecisionFixture, NonHotRelatedRecordTypesAreErased) {
    const TypeId base = record("WarmBase");
    const TypeId derived = record("WarmDerived", {{base, Visibility::Public}});
    CallExpr first(ParserToken::Kind::CallExpr, AstNodePtr{});
    CallExpr second(ParserToken::Kind::CallExpr, AstNodePtr{});
    setArgument(first, base);
    setArgument(second, derived);
    const FunctionDecision decision = decide(group({&first, &second}), /*hot=*/false, /*cold=*/false);

    ASSERT_EQ(decision.slots.size(), 1u);
    EXPECT_FALSE(decision.slots[0].isSpecialized());
    EXPECT_FALSE(decision.slots[0].representation().has_value());
    EXPECT_TRUE(decision.units.empty());
}

// Член-набор не может быть альтернативой значения: позиция открыта → T3.
TEST_F(DecisionFixture, TypeSetArgumentIsErased) {
    const TypeId nested = m_types->interner().getOrCreateTypeSetType("", {{typeOf(type::Int32), {}}, {typeOf(type::StrChar), {}}});
    ASSERT_NE(nested, INVALID_TYPE_ID);
    CallExpr call(ParserToken::Kind::CallExpr, AstNodePtr{});
    setArgument(call, nested);
    const FunctionDecision decision = decide(group({&call}), /*hot=*/false, /*cold=*/false);

    ASSERT_EQ(decision.slots.size(), 1u);
    EXPECT_FALSE(decision.slots[0].representation().has_value());
    EXPECT_TRUE(decision.units.empty());
}

// Native `ref` — не by-value хранимый член: представление не строится (T3).
TEST_F(DecisionFixture, NativeReferenceArgumentIsErased) {
    const TypeId nativeRef = m_types->interner().getOrCreateRefType(RefType::kRef, typeOf(type::Int32));
    ASSERT_NE(nativeRef, INVALID_TYPE_ID);
    CallExpr call(ParserToken::Kind::CallExpr, AstNodePtr{});
    setArgument(call, nativeRef);
    const FunctionDecision decision = decide(group({&call}), /*hot=*/false, /*cold=*/false);

    ASSERT_EQ(decision.slots.size(), 1u);
    EXPECT_FALSE(decision.slots[0].representation().has_value());
    EXPECT_TRUE(decision.units.empty());
}

// Единица специализации несёт ПОЗИЦИИ только многовариантных параметров; конкретная позиция (T1) в
// единицу не входит. Пин контракта `SpecializationUnit::params` (по нему кодоген читает представление
// по позиции параметра); позиции всех сайтов совпадают — иначе схлопывание по типам было бы неверным.
TEST_F(DecisionFixture, SpecializationUnitCarriesOnlySpecializedPositions) {
    const TypeId i32 = typeOf(type::Int32);
    const TypeId str = typeOf(type::StrChar);
    auto fn = std::make_unique<FuncDecl>("twin");
    fn->m_params.emplace();
    fn->m_params->push_back(std::make_shared<ArgNode>("a"));
    fn->m_params->push_back(std::make_shared<ArgNode>("b"));

    CallExpr first(ParserToken::Kind::CallExpr, AstNodePtr{});
    CallExpr second(ParserToken::Kind::CallExpr, AstNodePtr{});
    setTwoArguments(first, i32, i32);
    setTwoArguments(second, i32, str);

    FunctionGroup facts;
    FunctionGroupTestAccess::setNodes(facts, {fn.get()});
    FunctionGroupTestAccess::setBody(facts, fn.get());
    FunctionGroupTestAccess::setPolicy(facts, {0, 1}, /*admitted=*/true);
    FunctionGroupTestAccess::usage(facts).sites = {&first, &second};

    const FunctionDecision decision = decide(facts, /*hot=*/true, /*cold=*/false);
    ASSERT_EQ(decision.slots.size(), 2u);
    EXPECT_FALSE(decision.slots[0].isSpecialized()); // один тип -> T1
    EXPECT_TRUE(decision.slots[1].isSpecialized());
    ASSERT_EQ(decision.units.size(), 2u);
    for (const DecisionUnit& unit : decision.units) {
        ASSERT_EQ(unit.unit.params.size(), 1u);
        EXPECT_EQ(unit.unit.params[0].first, 1u);
    }
    EXPECT_EQ(decision.units[0].unit.params[0].second, i32);
    EXPECT_EQ(decision.units[1].unit.params[0].second, str);
}

} // namespace
} // namespace optimize
} // namespace trust
