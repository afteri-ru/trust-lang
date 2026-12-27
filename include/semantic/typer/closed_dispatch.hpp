#pragma once

// [call.runtime-dispatch]: планирование рантайм-выбора вызова `x.f(args)` при СТАТИЧЕСКОЙ неопределённости типа
// получателя. Закрытое множество (`:Variant`, набор-значение, замкнутая trust-иерархия) —
// генерируемый выбор по индексу/динамическому типу; открытое множество (`:Any`, типовой
// параметр) — явная диагностика (используйте `match`/явный каст). Диспетчер не является
// сущностью языка: план — единственный факт на `CallExpr` (пишет семантика, читает кодоген).

#include "semantic/core/pass.hpp"
#include "types/type_id.hpp"

#include <cstdint>
#include <optional>
#include <string_view>

namespace trust {

class CallExpr;

namespace semantic {

enum class ClosedDispatchStatus : std::uint8_t { kNotApplicable, kPlanned, kFailed };

struct ClosedDispatchOutcome {
    ClosedDispatchStatus status{ClosedDispatchStatus::kNotApplicable};
    TypeId resultType{INVALID_TYPE_ID};
};

/// Построить план закрытого рантайм-выбора для вызова `x.f(args)` (или выдать fail-closed
/// диагностику для открытого множества/неполного покрытия). `kNotApplicable` — получатель
/// статически определён (обычный путь разрешения).
[[nodiscard]] ClosedDispatchOutcome planClosedDispatch(AnalysisContext& actx, CallExpr& call, std::string_view memberName, TypeId receiverType,
                                                       TypeId expectedReturn);

} // namespace semantic

} // namespace trust
