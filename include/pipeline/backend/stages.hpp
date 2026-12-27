#pragma once

// Backend-конвейер (host-сторона): упорядоченная таблица стадий, их тела и prepare-подготовка.
// Идентичность стадий/раннер — `backend_stage_id.hpp` (его включают и плагины, не эту таблицу).
// Порядок стадий = порядок строк BACKEND_STAGE_LIST; тело стадии — данные строки (`run`):
// инструментальные стадии идут через трамплин `runInstrumentStage` (единый вход плагина
// `BackendAbi::runStage`), host-доменные и стаб-стадии — свои функции (`runVerifyStage`/`runNoopStage`).

#include "pipeline/backend/backend_prepare.hpp"
#include "pipeline/backend/backend_stage_id.hpp"

#include <array>
#include <cstddef>
#include <optional>
#include <span>
#include <string_view>

namespace trust::backend {

struct BackendAbi;

using BackendStageBody = StageOutcome (*)(StageId, BackendServices&, const BackendAbi*, const BackendRequest&, StageOutputs&);

class BackendRegistry;

/// Host-подготовка запросов стадий (данные семантики/путей; [pipeline.declarative]/[backend.no-reanalysis]/[artifacts.source-map]).
void prepareCppStage(StagePrepareContext& ctx, BackendRequest& req);
void prepareVerifyStage(StagePrepareContext& ctx, BackendRequest& req);

/// Единый предикат запроса стадии ([pipeline.declarative]): presence = request.
template <auto Slot>
bool slotRequested(const BackendRequest& req) noexcept {
    return (req.*Slot).has_value();
}

template <auto... Slots>
bool anySlotRequested(const BackendRequest& req) noexcept {
    return ((req.*Slots).has_value() || ...);
}

/// Запрос стадии `Solver`: слот `smt` (кодоген SMT) или `verify` (нужен план для доказательств).
inline bool solverRequested(const BackendRequest& req) noexcept {
    return anySlotRequested<&BackendRequest::smt, &BackendRequest::verify>(req);
}

/// Тело host-стадии `Verify` (домен `verify`, инструмент — через `SmtOps` плагина).
StageOutcome runVerifyStage(StageId kind, BackendServices& services, const BackendAbi* plugin, const BackendRequest& req, StageOutputs& out);
/// Тело host-стаба `Noop` (стадия без инструмента).
StageOutcome runNoopStage(StageId kind, BackendServices& services, const BackendAbi* plugin, const BackendRequest& req, StageOutputs& out);
/// Трамплин инструментальной стадии: исполняет единый вход плагина (`BackendAbi::runStage`).
StageOutcome runInstrumentStage(StageId kind, BackendServices& services, const BackendAbi* plugin, const BackendRequest& req, StageOutputs& out);

struct BackendStage {
    StageBodyKind bodyKind = StageBodyKind::Instrument;
    std::optional<BackendId> executor;
    BackendCapability capability = BackendCapability::None;
    /// Тело стадии (данные строки; тесты подменяют функцию той же сигнатуры).
    BackendStageBody run = nullptr;
    /// Host-подготовка запроса стадии (вызывается оркестратором до тела).
    StagePrepare prepare = nullptr;
    bool needsMir = false;
    bool (*requested)(const BackendRequest&) noexcept = nullptr;
};

inline constexpr std::array<BackendStage, static_cast<std::size_t>(StageId::kCount)> kBackendStages = {{
#define BACKEND_STAGE_ROW(Name, label, bodyKind, executor, capability, body, prepare, needsMir, requestedFn) \
    {bodyKind, executor, capability, body, prepare, needsMir, requestedFn},
    BACKEND_STAGE_LIST(BACKEND_STAGE_ROW)
#undef BACKEND_STAGE_ROW
}};

inline constexpr std::string_view kBackendStageNames[] = {
#define BACKEND_STAGE_NAME(Name, label, ...) label,
    BACKEND_STAGE_LIST(BACKEND_STAGE_NAME)
#undef BACKEND_STAGE_NAME
};

#undef BACKEND_STAGE_LIST

static_assert(kBackendStages.size() == static_cast<std::size_t>(StageId::kCount), "BACKEND_STAGE_LIST must cover every StageId");
static_assert(std::size(kBackendStageNames) == static_cast<std::size_t>(StageId::kCount), "BACKEND_STAGE_LIST must provide a name for every StageId");

/// Инварианты строк таблицы стадий (compile-time): тело и предикат заданы; классификация тела
/// согласована с исполнителем/capability (никакой неявной дискриминации по адресу функции).
constexpr bool validBackendStageTable() noexcept {
    for (const BackendStage& stage : kBackendStages) {
        if (stage.run == nullptr || stage.requested == nullptr) {
            return false;
        }
        if (stage.capability != BackendCapability::None && !backendCapabilityProvider(stage.capability).has_value()) {
            return false;
        }
        switch (stage.bodyKind) {
        case StageBodyKind::Instrument:
            if (!stage.executor.has_value() || static_cast<std::size_t>(*stage.executor) >= kBackendCount || stage.capability != BackendCapability::None ||
                stage.run != &runInstrumentStage) {
                return false;
            }
            break;
        case StageBodyKind::HostDomain:
            if (stage.executor.has_value() || stage.run == &runInstrumentStage || stage.run == &runNoopStage) {
                return false;
            }
            break;
        case StageBodyKind::HostStub:
            if (stage.executor.has_value() || stage.capability != BackendCapability::None || stage.run != &runNoopStage || stage.prepare != nullptr) {
                return false;
            }
            break;
        }
    }
    return true;
}
static_assert(validBackendStageTable(), "BACKEND_STAGE_LIST violates stage table invariants");

[[nodiscard]] constexpr std::string_view backendStageName(StageId kind) noexcept {
    return kBackendStageNames[static_cast<std::size_t>(kind)];
}

/// Исполняет запрошенные стадии в порядке таблицы. false — конвейер остановлен.
/// `prepare` — host-контекст для prepare-хуков строк (данные семантики/путей; nullptr — без подготовки).
bool runBackendStages(std::span<const BackendStage> stages, const BackendRegistry& registry, BackendServices& services, BackendRequest& req, StageOutputs& out,
                      StagePrepareContext* prepare = nullptr);

} // namespace trust::backend
