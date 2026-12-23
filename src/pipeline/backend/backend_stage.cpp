#include "pipeline/backend/stages.hpp"

#include "pipeline/backend/backend_plugin.hpp"
#include "semantic/analysis_api.hpp"
#include "utils/utils.hpp"

#include <format>
#include <optional>
#include <span>
#include <string_view>

namespace trust {
namespace backend {

StageOutcome runInstrumentStage(StageId kind, BackendServices& services, const BackendAbi* plugin, const BackendRequest& req, StageOutputs& out) {
    EXPECT(plugin != nullptr && "an instrument stage requires a loaded backend plugin");
    EXPECT(plugin->runStage != nullptr && "a backend plugin must provide a stage runner ([backend.boundary-by-tool])");
    return plugin->runStage(kind, services, req, out);
}

bool runBackendStages(std::span<const BackendStage> stages, const BackendRegistry& registry, BackendServices& services, BackendRequest& req, StageOutputs& out,
                      StagePrepareContext* prepare) {
    for (std::size_t index = 0; index < stages.size(); ++index) {
        const BackendStage& stage = stages[index];
        if (!stage.requested(req)) {
            continue;
        }
        const std::string_view stage_name = backendStageName(static_cast<StageId>(index));
        if (req.ctx.hir == nullptr) {
            reportInternalError(services.services.diag(), services.opts.allow_semantic_on_errors, std::format("backend stage '{}' requires HIR", stage_name));
            return false;
        }
        if (stage.needsMir && req.ctx.mir == nullptr) {
            reportInternalError(services.services.diag(), services.opts.allow_semantic_on_errors, std::format("backend stage '{}' requires MIR", stage_name));
            return false;
        }
        // Связь «стадия → исполнитель/capability» — данными таблицы ([fact.owner]/[pipeline.declarative]/[backend.boundary-by-tool]): запрошенная стадия
        // требует загруженного плагина-поставщика; отсутствие — ЕДИНЫЙ fail-closed ([diag.fail-closed]), а не ICE.
        std::optional<BackendId> provider = stage.executor;
        if (!provider.has_value() && stage.capability != BackendCapability::None) {
            provider = backendCapabilityProvider(stage.capability);
        }
        const BackendAbi* plugin = nullptr;
        if (provider.has_value()) {
            plugin = registry.abi(*provider);
            if (plugin == nullptr) {
                registry.reportUnavailable(*provider);
                return false;
            }
        }
        EXPECT(stage.run != nullptr && "every backend stage row must define a body");
        if (stage.prepare != nullptr) {
            EXPECT(prepare != nullptr && "backend stage prepare requires the prepare context");
            stage.prepare(*prepare, req);
        }
        if (stage.run(static_cast<StageId>(index), services, plugin, req, out) == StageOutcome::Error) {
            return false;
        }
    }
    return true;
}

} // namespace backend
} // namespace trust
