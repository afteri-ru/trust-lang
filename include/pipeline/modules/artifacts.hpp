// Единственная проекция набора модульных артефактов: её читают и генерация, и dep-граф.
#pragma once

#include "driver/options.hpp"
#include "location/module_index.hpp"

#include <filesystem>
#include <vector>

namespace trust {

class ModuleLoader;

/// Модульный артефакт: заголовок получает каждый импортируемый модуль; `.cppt` — только при
/// out-of-line определениях (`cppPath` пусто — отдельная единица трансляции не нужна).
struct ModuleArtifact {
    ModuleIndex index;
    std::filesystem::path sourcePath;
    std::filesystem::path headerPath;
    std::filesystem::path cppPath;
};

[[nodiscard]] std::vector<ModuleArtifact> moduleArtifactSet(ModuleLoader& loader, const PipelineOpts& opts, ModuleIndex mainModuleIndex);

} // namespace trust