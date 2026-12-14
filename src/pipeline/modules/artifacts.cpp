#include "pipeline/modules/artifacts.hpp"

#include "location/module_name.hpp"
#include "module_loader/module_export.hpp"
#include "module_loader/module_loader.hpp"

#include <cstddef>
#include <string_view>
#include <utility>

namespace trust {

std::vector<ModuleArtifact> moduleArtifactSet(ModuleLoader& loader, const PipelineOpts& opts, ModuleIndex mainModuleIndex) {
    (void)opts; // путь — свойство пакета (computeCpptPath/computeStdlib*Path), не модуля
    std::vector<ModuleArtifact> artifacts;
    artifacts.reserve(loader.moduleCount());
    for (std::size_t i = 0; i < loader.moduleCount(); ++i) {
        const ModuleIndex index{i};
        if (!loader.isLoaded(index)) {
            continue;
        }
        const bool isMain = index == mainModuleIndex;
        const std::string_view logical_name = loader.moduleLogicalName(index);
        const bool importable = !moduleEncodedName(logical_name).empty();
        // Неимпортируемый НЕ-главный модуль артефактов не даёт (диагностика уже выдана загрузчиком).
        // Главный модуль всегда принадлежит пакету program (его `_main_`/top-level тело).
        if (!importable && !isMain) {
            continue;
        }
        ModuleArtifact artifact{index, std::filesystem::path(loader.modulePath(index)), isMain, loader.isStdlibModule(index), false};
        // Модуль с out-of-line определениями входит в `.cppt` своего пакета. Главный модуль
        // всегда эмитится в программу (entry/тело), поэтому признак для него не нужен.
        if (!isMain && importable && loader.interfaceFacts(index).hasOutOfLineDefinitions) {
            artifact.hasOutOfLine = true;
        }
        artifacts.push_back(std::move(artifact));
    }
    return artifacts;
}

bool programPackageIsMultiModule(ModuleLoader& loader, const PipelineOpts& opts, ModuleIndex mainModuleIndex) {
    std::size_t programModules = 0;
    for (const ModuleArtifact& artifact : moduleArtifactSet(loader, opts, mainModuleIndex)) {
        if (!artifact.isStdlib && ++programModules > 1) {
            return true;
        }
    }
    return false;
}

} // namespace trust