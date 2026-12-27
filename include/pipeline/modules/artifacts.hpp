// Единственная проекция набора модульных артефактов: её читают и генерация, и dep-граф.
#pragma once

#include "driver/options.hpp"
#include "location/decl_id.hpp"
#include "location/module_index.hpp"
#include "pipeline/backend/backend.hpp"

#include <filesystem>
#include <set>
#include <string>
#include <vector>

namespace trust {

class ModuleLoader;
class SemanticModel;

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

/// Заголовки пакетов компиляции (пути + имена файлов): уникальный владелец факта «модуль → пакет».
struct PackageHeaders {
    std::filesystem::path programPath;
    std::filesystem::path stdlibPath;
    std::string programName;
    std::string stdlibName;
};

[[nodiscard]] PackageHeaders packageHeaders(const ModuleLoader& loader, const PipelineOpts& opts, ModuleIndex mainModuleIndex);

/// Контекст резолвера имени заголовка пакета (владельцы данных для плоского callback ABI).
struct PackageHeaderNameContext {
    const PackageHeaders* headers = nullptr;
    const ModuleLoader* loader = nullptr;
};

/// Резолвер имени заголовка пакета для модуля-владельца (единая формула для фаз и генерации):
/// плоский callback (ctx + fn) — передаётся в ABI без `std::function`.
[[nodiscard]] std::string packageHeaderNameOf(const void* ctx, ModuleIndex owner);

/// Есть ли у модуля явная entry-функция (`<модуль>_main_`, DSL `@main`).
[[nodiscard]] bool moduleHasEntryFunction(ModuleLoader& loader, ModuleIndex moduleIdx);

/// Экспортный вход C++-проекции заголовка модуля: host разрешает семантику (экспорты/определения,
/// forward-пары) и передаёт данные плагину ([backend.no-reanalysis]/[backend.boundary-by-tool]); подавленные объявления — `suppressedDecls`.
/// `excludeModuleVars` — не публиковать VarDecl-ы модуля (скрипт в single-file: переменные становятся
/// локальными в синтезированной entry, а не глобальными символами заголовка).
[[nodiscard]] backend::CppHeaderInput buildCppHeaderInput(ModuleLoader& loader, const SemanticModel& semantics, ModuleIndex moduleIdx,
                                                          const std::set<DeclId>& suppressedDecls = {}, bool excludeModuleVars = false);

} // namespace trust