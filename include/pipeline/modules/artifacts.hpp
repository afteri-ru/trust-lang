// Единственная проекция набора модульных артефактов: её читают и генерация, и dep-граф.
#pragma once

#include "driver/options.hpp"
#include "location/module_index.hpp"

#include <filesystem>
#include <vector>

namespace trust {

class ModuleLoader;

/// Модульный артефакт: каждый загруженный модуль принадлежит РОВНО одному пакету компиляции
/// (program = main + пользовательские модули; stdlib = stdlib-модули). Заголовок и `.cppt`
/// агрегируются ПО ПАКЕТАМ (один `.hppt` + один `.cppt` на пакет), поэтому путь — свойство
/// пакета, а не модуля.
struct ModuleArtifact {
    ModuleIndex index;
    std::filesystem::path sourcePath;
    bool isMain = false;       ///< главный модуль (entry программы), всегда в пакете program
    bool isStdlib = false;     ///< модуль из корня stdlib (пакет stdlib)
    bool hasOutOfLine = false; ///< out-of-line определения → вклад в `.cppt` пакета
};

[[nodiscard]] std::vector<ModuleArtifact> moduleArtifactSet(ModuleLoader& loader, const PipelineOpts& opts, ModuleIndex mainModuleIndex);

/// Пакет программы содержит БОЛЕЕ ОДНОГО модуля (есть пользовательские модули помимо main).
/// Только тогда главный TU агрегируется как единица пакета (`#include "<stem>.hppt"` + тела модулей);
/// одно-модульный пакет остаётся САМОДОСТАТОЧНЫМ TU (объявления + тела), заголовок — отдельный артефакт.
[[nodiscard]] bool programPackageIsMultiModule(ModuleLoader& loader, const PipelineOpts& opts, ModuleIndex mainModuleIndex);

} // namespace trust