#include "optimize/analysis/decision.hpp"

#include "ast/ast_nodes.hpp"
#include "ast/value_slots.hpp"
#include "ir/hotness.hpp"
#include "optimize/analysis/classify.hpp"
#include "optimize/analysis/inventory.hpp"
#include "optimize/analysis/report.hpp"
#include "types/call.hpp"
#include "types/union_closure.hpp"
#include "utils/error.hpp"

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace trust::optimize {

namespace {

/// C++-идентичность кортежа представлений специализированных позиций: совпадают и ПОЗИЦИИ, и типы
/// (единственный владелец сравнения типов — `FunctionIdentity::sameSemanticType`: структурная форма,
/// встроенные representation-алиасы раскрываются, пользовательский алиас остаётся номинальным).
/// Равенство TypeId здесь неверно: разные TypeId могут отображаться в один C++-тип, и перегрузки
/// стали бы неразличимы. Сравнение позиций делает схлопывание fail-closed при нарушении инварианта
/// «набор специализированных позиций один для всех сайтов».
bool sameUnit(const FunctionIdentity& identity, const std::vector<std::pair<std::size_t, TypeId>>& a, const std::vector<std::pair<std::size_t, TypeId>>& b) {
    if (a.size() != b.size()) {
        return false;
    }
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (a[i].first != b[i].first || !identity.sameSemanticType(a[i].second, b[i].second)) {
            return false;
        }
    }
    return true;
}

/// Причина, по которой позиция не получает общего представления (у открытого/невыразимого набора).
[[nodiscard]] std::string_view rejectionReason(UnionRejection rejection) {
    switch (rejection) {
    case UnionRejection::kOpenMember:
        return "the argument-type set is open (trust::Any/Auto/INVALID)";
    case UnionRejection::kMemberIsSet:
        return "the argument type is a type set (a value set cannot be a concrete alternative)";
    case UnionRejection::kNonStorable:
        return "the argument type has no by-value C++ representation (native reference / requirement / pack)";
    case UnionRejection::kNominalSubtype:
        return "related record types cannot share one by-value representation (the value would be sliced)";
    case UnionRejection::kEmpty:
        return "no argument types were observed";
    case UnionRejection::kNotInterned:
        return "the argument-type set could not be interned";
    case UnionRejection::kNone:
        break;
    }
    FAULT("rejectionReason: kNone is not a rejection");
}

/// Имя типа аргумента для диагностики. Для уровня — текст `kReprLevels` ([fact.owner]: второго текста про тот
/// же уровень нет), для конкретного типа — имя реестра владельца.
[[nodiscard]] std::string describeArgumentType(TypeId argType, const TypeReadModel& reg) {
    const ReprLevel level = valueLevelOf(argType, reg);
    if (level != ReprLevel::Concrete) {
        return std::string(reprLevelDisplay(level));
    }
    return std::string(reg.printer().typeNameOf(argType));
}

} // namespace

FunctionHotness hotnessOf(const FunctionGroup& group, const flow::HotnessModel& hotness) noexcept {
    FunctionHotness result;
    for (const FuncDecl* node : group.nodes()) {
        result.hot = result.hot || hotness.isHotFunction(node);
        result.cold = result.cold || hotness.isColdFunction(node);
    }
    return result;
}

FunctionDecision decideRepresentation(UnionClosurePort port, const FunctionGroup& group, const FunctionHotness& hotness, DiagnosticEngine& diag,
                                      const Options& options, ReprLimit limit) {
    EXPECT(group.body() != nullptr && "a decision requires the group body (eligibility admits it)");
    const std::vector<std::size_t>& untyped = group.candidatePositions();
    const std::vector<const CallExpr*>& sites = group.usage().sites;
    const FuncDecl& repr = *group.body();
    const bool hot = hotness.hot;
    const bool cold = hotness.cold;
    FunctionDecision decision;
    decision.slots.reserve(untyped.size());
    for (const std::size_t position : untyped) {
        SlotDecision slot;
        slot.position = position;
        decision.slots.push_back(slot);
    }
    if (decision.slots.empty()) {
        return decision;
    }

    const TypeReadModel& reg = port.readTypes();
    const auto paramRange = [&](std::size_t slotIndex) {
        const Parameter* param = ast::parameterAt(repr, decision.slots[slotIndex].position);
        if (param != nullptr) {
            return param->range();
        }
        return repr.range();
    };
    // Причина отсутствия представления — в точке решения (T2/T3). Причины, установленные другими
    // зонами (наблюдение/ABI/binding/value-use), сообщает своя зона. Причины НЕ храним ([write-point-check]).
    const auto reportErased = [&](std::size_t slotIndex, std::string_view why) {
        const bool exceeded = reportRepresentation(diag, options, paramRange(slotIndex), limit, ReprLevel::Any, why);
        if (!exceeded) {
            return;
        }
        const std::size_t position = decision.slots[slotIndex].position;
        for (const CallExpr* call : sites) {
            const TypeId argType = argumentTypeAt(*call, position);
            if (valueLevelOf(argType, reg) == ReprLevel::Concrete) {
                continue;
            }
            const AstNodeBase* arg = ast::argumentValueAt(*call, position);
            if (arg == nullptr) {
                continue; // аргумента нет — он не «шире concrete» (нет предмета диагностики)
            }
            reportWideArgument(diag, options, arg->range(), describeArgumentType(argType, reg));
        }
    };

    if (sites.empty()) {
        // Отсутствие наблюдений — не выбор стадии: это отсутствие факта, поэтому политика
        // `arg-type-limit` здесь не применяется (только аудит, если он включён). Иначе мёртвая
        // функция давала бы Error при `-farg-type-limit=concrete`.
        for (std::size_t k = 0; k < decision.slots.size(); ++k) {
            reportWidenAudit(diag, options, paramRange(k), ReprLevel::Any, "no call sites were observed; the representation is not derived");
        }
        return decision; // нет наблюдений — представление не решается (T3)
    }

    bool anySpecialized = false;
    // Замкнутость набора — ОДИН вызов канонизатора владельца с политикой представления ([fact.single-derivation]):
    // дедуп + сведение ТОЛЬКО арифметики; иерархия записей не сводится (срезка), не-by-value
    // члены отвергаются. Открытая позиция не отменяет решения остальных.
    for (std::size_t k = 0; k < decision.slots.size(); ++k) {
        const std::size_t position = decision.slots[k].position;
        std::vector<TypeId> column;
        column.reserve(sites.size());
        for (const CallExpr* call : sites) {
            column.push_back(argumentTypeAt(*call, position));
        }
        const UnionClosure closed = closedUnionOf(port, column, UnionReduction::kRepresentableTypes);
        if (!closed.type.has_value()) {
            // `@[cold@]` приоритетнее `@[hot@]` во ВСЕХ ветвях: холодная функция не специализируется.
            // Иерархия записей не имеет общего by-value представления (срезка) — T1/T2 недоступны, T3.
            if (cold) {
                reportErased(k, "related record types have no common by-value representation; @[cold@] forbids specialization");
                continue;
            }
            if (closed.rejection == UnionRejection::kNominalSubtype && hot) {
                // Точные типы сайтов различимы C++-перегрузкой: специализация безопасна (без срезки).
                decision.slots[k].kind = SlotDecision::Specialized{};
                anySpecialized = true;
                continue;
            }
            reportErased(k, rejectionReason(closed.rejection));
            continue;
        }
        if (!isTypeSetType(*closed.type, reg)) {
            decision.slots[k].kind = SlotDecision::Concrete{*closed.type}; // T1 — применяется всегда
            continue;
        }
        if (cold) {
            // `@[cold@]` запрещает ТОЛЬКО специализацию: закрытый набор несравнимых типов остаётся T2
            // (одно тело, без дублирования; параметр не наблюдаем — альтернатива выбором не пользуется).
            decision.slots[k].kind = SlotDecision::Concrete{*closed.type};
            (void)reportRepresentation(diag, options, paramRange(k), limit, ReprLevel::Variant,
                                       "the argument types are incomparable; @[cold@] forbids specialization only");
            continue;
        }
        if (hot) {
            decision.slots[k].kind = SlotDecision::Specialized{};
            anySpecialized = true;
            continue;
        }
        decision.slots[k].kind = SlotDecision::Concrete{*closed.type}; // T2 — замкнутый набор без hot
        (void)reportRepresentation(diag, options, paramRange(k), limit, ReprLevel::Variant, "the argument types are incomparable and the function is not hot");
    }

    if (!anySpecialized) {
        return decision;
    }

    // Единицы специализации: наблюдаемые кортежи КОНКРЕТНЫХ типов. C++-эквивалентные кортежи
    // схлопываются — иначе один HIR дал бы две неразличимые C++-функции.
    const auto identity = reg.identity();
    for (const CallExpr* call : sites) {
        std::vector<std::pair<std::size_t, TypeId>> params;
        params.reserve(decision.slots.size());
        for (const SlotDecision& slot : decision.slots) {
            if (!slot.isSpecialized()) {
                continue;
            }
            const TypeId type = argumentTypeAt(*call, slot.position);
            EXPECT(type != INVALID_TYPE_ID && "a specialized slot requires a concrete argument type at every site");
            params.emplace_back(slot.position, type);
        }
        DecisionUnit* unit = nullptr;
        for (DecisionUnit& candidate : decision.units) {
            if (sameUnit(identity, candidate.unit.params, params)) {
                unit = &candidate;
                break;
            }
        }
        if (unit == nullptr) {
            decision.units.push_back(DecisionUnit{.unit = representation::SpecializationUnit{.params = std::move(params)}, .sites = {}});
            unit = &decision.units.back();
        }
        unit->sites.push_back(call);
    }
    return decision;
}

} // namespace trust::optimize
