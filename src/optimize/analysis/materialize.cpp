#include "optimize/analysis/materialize.hpp"

#include "ast/ast_nodes.hpp"
#include "ast/value_slots.hpp"
#include "optimize/analysis/inventory.hpp"
#include "utils/error.hpp"

#include <cstddef>
#include <optional>
#include <utility>

namespace trust::optimize {

void materializeGroup(const FunctionGroup& group, FunctionDecision& decision, representation::RepresentationTable& representations) {
    // Базовая запись — на КАЖДЫЙ узел функции (у каждого свой `Parameter`-слот).
    for (const FuncDecl* node : group.nodes()) {
        for (const SlotDecision& slot : decision.slots) {
            const std::optional<TypeId> representation = slot.representation();
            if (!representation.has_value()) {
                continue;
            }
            const Parameter* arg = ast::parameterAt(*node, slot.position);
            EXPECT(arg != nullptr && "nodes of one function must share parameter positions");
            representations.add(arg, *representation);
        }
    }

    if (decision.units.empty()) {
        return;
    }
    // Единицы — факт ФУНКЦИИ: одна запись на ОПРЕДЕЛЕНИЕ (узел с телом; он же эмитится кодогеном),
    // прочие узлы адресуются ему.
    const FuncDecl* canonical = group.body();
    EXPECT(canonical != nullptr && "specialization units require the group body (decision admits it)");
    for (const FuncDecl* node : group.nodes()) {
        if (node != canonical) {
            representations.aliasDeclaration(node, canonical);
        }
    }
    // Единицы пишутся ДО адресации сайтов: `addSiteUnit` проверяет «функция имеет единицы,
    // номер в диапазоне» в точке записи ([write-point-check]), а не читатель.
    for (DecisionUnit& unit : decision.units) {
        representations.addSpecialization(canonical, std::move(unit.unit));
    }
    // Сайт → ВЫБРАННАЯ единица: единственная адресация для кодогена.
    for (std::size_t ordinal = 0; ordinal < decision.units.size(); ++ordinal) {
        const DecisionUnit& unit = decision.units[ordinal];
        for (const CallExpr* call : unit.sites) {
            EXPECT(call != nullptr && "a specialization unit carries its call sites");
            representations.addSiteUnit(*call, canonical, ordinal);
        }
    }
}

} // namespace trust::optimize
