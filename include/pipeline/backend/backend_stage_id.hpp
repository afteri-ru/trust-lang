#pragma once

// Идентичность стадий бэкенд-конвейера: StageId, классификация строки и единый раннер плагина ([backend.boundary-by-tool]).
// Заголовок не зависит от host-таблицы/оркестратора: его включают плагины и value-контракт ABI.

#include "pipeline/backend/backend.hpp"

#include <optional>

namespace trust::backend {

/// Кто исполняет тело стадии (классификация — данные строки, [pipeline.declarative]/[backend.boundary-by-tool]).
enum class StageBodyKind { Instrument, HostDomain, HostStub };

/// Строки таблицы: (Name, label, bodyKind, executor, capability, body, prepare, needsMir, requestedFn).
/// `capability` — контракт, который запрашивает стадия (поставщик разрешается реестром; [backend.boundary-by-tool]/[target.facts-owner]).
/// `prepare` — host-подготовка запроса стадии (данные семантики/путей; [pipeline.declarative]/[backend.no-reanalysis]/[artifacts.source-map]).
#define BACKEND_STAGE_LIST(M)                                                                                                                                \
    M(Solver, "solver", StageBodyKind::Instrument, BackendId::Smt, BackendCapability::None, runInstrumentStage, nullptr, /*needsMir=*/true, solverRequested) \
    M(Cpp, "cpp", StageBodyKind::Instrument, BackendId::Cpp, BackendCapability::None, runInstrumentStage, prepareCppStage, /*needsMir=*/false,               \
      slotRequested<&BackendRequest::cpp>)                                                                                                                   \
    M(Llvm, "llvm", StageBodyKind::Instrument, BackendId::Llvm, BackendCapability::None, runInstrumentStage, nullptr, /*needsMir=*/false,                    \
      slotRequested<&BackendRequest::llvm>)                                                                                                                  \
    M(Verify, "verify", StageBodyKind::HostDomain, std::nullopt, BackendCapability::SmtSolver, runVerifyStage, prepareVerifyStage, /*needsMir=*/true,        \
      slotRequested<&BackendRequest::verify>)                                                                                                                \
    M(Noop, "noop", StageBodyKind::HostStub, std::nullopt, BackendCapability::None, runNoopStage, nullptr, /*needsMir=*/false,                               \
      slotRequested<&BackendRequest::noop>)

enum class StageId : int {
#define BACKEND_STAGE_ENUM(Name, ...) Name,
    BACKEND_STAGE_LIST(BACKEND_STAGE_ENUM)
#undef BACKEND_STAGE_ENUM
        kCount
};

/// Раннер плагина: единый вход тела стадии (`BackendAbi::runStage`), диспетчеризация по `StageId` — в плагине.
using StageRunner = StageOutcome (*)(StageId, BackendServices&, const BackendRequest&, StageOutputs&);

} // namespace trust::backend