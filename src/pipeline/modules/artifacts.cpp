#include "pipeline/modules/artifacts.hpp"

#include "location/module_name.hpp"
#include "module_loader/module_export.hpp"
#include "module_loader/module_loader.hpp"
#include "pipeline/paths/paths.hpp"

#include <cstddef>
#include <string_view>
#include <utility>

namespace trust {

std::vector<ModuleArtifact> moduleArtifactSet(ModuleLoader& loader, const PipelineOpts& opts, ModuleIndex mainModuleIndex) {
    const std::filesystem::path build_dir = computeBuildDir(opts);
    std::vector<ModuleArtifact> artifacts;
    artifacts.reserve(loader.moduleCount());
    for (std::size_t i = 0; i < loader.moduleCount(); ++i) {
        const ModuleIndex index{i};
        if (index == mainModuleIndex || !loader.isLoaded(index)) {
            continue;
        }
        const std::string_view logical_name = loader.moduleLogicalName(index);
        // Неимпортируемый модуль (нет корректного заголовка) не даёт артефактов: диагностика уже
        // выдана загрузчиком, а `moduleHeaderPath` для такого имени — контрактная ошибка.
        if (moduleEncodedName(logical_name).empty()) {
            continue;
        }
        const bool builtin = loader.isStdlibModule(index);
        ModuleArtifact artifact{index, std::filesystem::path(loader.modulePath(index)), moduleHeaderPath(build_dir, logical_name, builtin), {}};
        if (loader.interfaceFacts(index).hasOutOfLineDefinitions) {
            artifact.cppPath = moduleCppPath(build_dir, loader.modulePath(index), builtin);
        }
        artifacts.push_back(std::move(artifact));
    }
    return artifacts;
}

} // namespace trust