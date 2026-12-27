#pragma once

// Зона «решение о представлении» (cost-model): замкнутость набора типов позиции вычисляет
// ЕДИНЫЙ канонизатор владельца (`closedUnionOf` с политикой), cost-model выбирает T1/T2/T3 и единицы
// специализации. Различимость единиц — идентичность типов у владельца
// (`FunctionIdentity::sameSemanticType`), а не равенство TypeId: разные TypeId могут отображаться
// в один C++-тип ([fact.owner]/[fact.single-derivation]).

#include "optimize/analysis/binding.hpp"
#include "optimize/analysis/level.hpp"
#include "representation/table.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <variant>
#include <vector>

namespace trust {
class CallExpr;
class UnionClosurePort;

namespace flow {
class HotnessModel;
} // namespace flow

} // namespace trust

namespace trust::optimize {

/// Решение по ОДНОЙ нетипизированной позиции — ровно одно из трёх состояний (невозможные
/// комбинации не представимы, [fact.owner]):
///   * `kConcrete` — общее представление T1/T2;
///   * `kSpecialized` — представление берётся из единицы специализации сайта;
///   * `kErased` — T3 (`trust::Any`), факта нет.
struct SlotDecision {
    struct Concrete {
        TypeId representation{INVALID_TYPE_ID};
    };
    struct Specialized {};
    struct Erased {};

    std::size_t position = 0; ///< индекс параметра в `FuncDecl::m_params`
    std::variant<Concrete, Specialized, Erased> kind{Erased{}};

    [[nodiscard]] bool isSpecialized() const noexcept { return std::holds_alternative<Specialized>(kind); }
    /// T1/T2-представление; `nullopt` — T3/специализация.
    [[nodiscard]] std::optional<TypeId> representation() const noexcept {
        if (const auto* c = std::get_if<Concrete>(&kind)) {
            return c->representation;
        }
        return std::nullopt;
    }
};

/// Единица специализации в РЕШЕНИИ: единая форма факта (`representation::SpecializationUnit`) и
/// САЙТЫ, выбравшие эту единицу. Сайт принадлежит единице — связь контейнеров по индексу не нужна ([fact.no-ordinal-coupling]).
struct DecisionUnit {
    representation::SpecializationUnit unit;
    std::vector<const CallExpr*> sites;
};

/// Решение по ОДНОЙ функции (объявлению, а не узлу: пишется на все её узлы).
struct FunctionDecision {
    std::vector<SlotDecision> slots; ///< по записи на каждую нетипизированную позицию
    std::vector<DecisionUnit> units; ///< единицы специализации в порядке первого выбора ([determinism.reproducibility])
};

/// Горячесть группы — вход cost-model. Подсказки/цикл приходят из read-model владельца
/// (`FlowAnalyses`) на узлы группы; `@[cold@]` приоритетнее `@[hot@]`/цикла (правило читает decision)
/// и запрещает ТОЛЬКО специализацию: T1/T2 выбираются по набору типов общим правилом.
struct FunctionHotness {
    bool hot = false;
    bool cold = false;
};

[[nodiscard]] FunctionHotness hotnessOf(const FunctionGroup& group, const flow::HotnessModel& hotness) noexcept;

/// Единицы специализации: наблюдаемые кортежи КОНКРЕТНЫХ типов. C++-эквивалентные кортежи
/// схлопываются — иначе один HIR дал бы две неразличимые C++-функции; сайт входит в СВОЮ единицу.
/// `limit` — порог политики (`arg-type-limit`); применяется только к решениям стадии.
[[nodiscard]] FunctionDecision decideRepresentation(UnionClosurePort port, const FunctionGroup& group, const FunctionHotness& hotness, DiagnosticEngine& diag,
                                                    const Options& options, ReprLimit limit);

} // namespace trust::optimize