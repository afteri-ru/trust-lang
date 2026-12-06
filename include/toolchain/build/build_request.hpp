// Входы сборки generated-программы: всё, что вычислил конвейер, и опции драйвера.
// Значения — данные, не владельцы фактов: цель .cppt принадлежит `pipeline`, опции — `driver`.
#pragma once

#include "driver/options.hpp"
#include "toolchain/build/link_plan.hpp"

#include <filesystem>
#include <string>
#include <vector>

namespace trust::toolchain {

/// Подкаталог каталога сборки для распакованного stdlib (`-Istdlib/include`).
inline constexpr std::string_view kStdlibSubdir = "stdlib";

/// Запрос сборки: артефакты конвейера + опции драйвера. Передаётся по константной ссылке
/// в prepareBuildInputs/composeBuildConf/writeBuildFiles/compileAndLink.
struct BuildRequest {
    std::filesystem::path cpptPath;                     ///< главный `.cppt`; build_dir = parent_path()
    std::vector<std::filesystem::path> moduleCpptPaths; ///< `.cppt` импортированных модулей
    std::string moduleArtifactSubdir;                   ///< подкаталог артефактов stdlib-модулей (пусто — нет)
    std::vector<std::string> runtimeHeaders;            ///< заголовки, реально использованные кодом
    std::vector<std::string> linkLibs;                  ///< логические имена `@[link("...")]`
    std::string entryFunctionName;                      ///< entry-функция (`<модуль>_main_`)
    std::string entryParams;                            ///< C++-типы параметров entry
    std::string cppStandard;                            ///< `TargetContract::targetInfo().cpp_standard`
    std::string targetDevice;                           ///< `TargetContract::targetInfo().device` (R37)
    CompileMode compileMode = CompileMode::Executable;
    RuntimeLink runtimeLink = RuntimeLink::Static;
    bool singleFile = false; ///< main-обёртка встроена в главный `.cppt`
    bool verbose = false;
    std::string compiler;                 ///< CXX/LD для make (пусто — из Makefile)
    std::string compilerOptions;          ///< `-f...` опции пользователя
    std::vector<std::string> linkDirs;    ///< `-L<dir>`
    std::vector<std::string> includeDirs; ///< `-I<dir>` (легаси-заголовки): пробрасываются в CXXFLAGS
    std::string syncDeadlockTimeout;      ///< `-fsync-deadlock=<...>` для main-обёртки
    std::filesystem::path outputFile;     ///< `-o`: копия артефакта
};

/// Однократно вычисленные входы сборки (prepareBuildInputs).
struct BuildInputs {
    std::filesystem::path mainCpptPath; ///< `_main.cppt` (пусто в single-file режиме)
    std::vector<std::string> headers;   ///< заголовки, извлечённые из runtime-библиотеки
    LinkPlan linkPlan;                  ///< линковочный контракт провайдеров
    std::filesystem::path stdlibDir;    ///< распакованный stdlib (пусто без stdlib)
    std::filesystem::path packagesDir;  ///< каталог распакованных provider-пакетов
};

} // namespace trust::toolchain