// Драйвер сборки/запуска: оркестрация поверх артефактов конвейера. Семантики компиляции здесь
// нет: `.cppt`/`.hpp` производит `pipeline`, build-каталог и make — `toolchain`.
#include "builddriver/build.hpp"

#include "driver/codegen_args.hpp"
#include "location/module_name.hpp"
#include "pipeline/paths/paths.hpp"
#include "pipeline/pipeline.hpp"
#include "toolchain/build.hpp"
#include "toolchain/cache.hpp"
#include "utils/error.hpp"
#include "utils/utils.hpp"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#ifndef _WIN32
#include <sys/wait.h>
#endif

namespace trust {

namespace {

namespace fs = std::filesystem;

/// Путь исполняемого файла при `--run`: `-o`, иначе `<build_dir>/<stem>`.
fs::path runExecutablePath(const PipelineOpts& opts, const fs::path& cpptPath) {
    if (!opts.output_file.empty()) {
        return fs::path(opts.output_file);
    }
    return cpptPath.parent_path() / cpptPath.stem();
}

int runExecutable(const fs::path& exe, const std::vector<std::string>& args) {
    toolchain::prepareRunEnvironment();
    std::string command = "'" + exe.string() + "'";
    for (const std::string& arg : args) {
        command += " '";
        for (const char c : arg) {
            command += (c == '\'') ? std::string("'\\''") : std::string(1, c);
        }
        command += "'";
    }
    const int status = std::system(command.c_str());
#ifndef _WIN32
    return (status != -1 && WIFEXITED(status)) ? WEXITSTATUS(status) : status;
#else
    return status;
#endif
}

/// Кеш `--run`: запись `.debug_trust_hash` валидна (версия, @opts, @deps, хеши файлов) и
/// бинарник принадлежит ЭТОЙ программе — запускаем без перекомпиляции.
std::optional<int> tryRunCached(const PipelineOpts& opts) {
    if (!opts.run || opts.compile_mode != CompileMode::Executable) {
        return std::nullopt;
    }
    const fs::path cpptForExe = opts.output_file.empty() ? computeCpptPath(opts) : fs::path{};
    const fs::path exe = runExecutablePath(opts, cpptForExe);
    std::error_code ec;
    if (!fs::exists(exe, ec) || !toolchain::runCacheValid(exe, fs::path(opts.input_file), codegenArgsRecord(opts))) {
        return std::nullopt;
    }
    if (opts.verbose) {
        trust::errs() << "info: source unchanged, running cached " << exe.string() << "\n";
    }
    return runExecutable(exe, opts.run_args);
}

bool containsHeader(const std::vector<std::string>& headers, std::string_view header) {
    return std::find(headers.begin(), headers.end(), header) != headers.end();
}

/// Однофайловый режим: main-обёртка дописывается в тот же `.cppt` (отдельного `_main.cppt` нет).
/// Entry обязан присутствовать в сгенерированном тексте — иначе build дал бы `undefined main`;
/// отсутствие entry — ошибка языка (библиотека без entry не собирается как executable).
bool appendSingleFileMain(const toolchain::BuildRequest& spec, const PipelineOpts& opts) {
    std::ifstream input(spec.cpptPath);
    if (!input) {
        trust::errs() << "error: cannot read generated file '" << spec.cpptPath.string() << "'\n";
        return false;
    }
    const std::string text((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
    if (text.find(spec.entryFunctionName + "(") == std::string::npos) {
        trust::errs() << "error: single-file mode requires entry function '" << spec.entryFunctionName << "' in " << spec.cpptPath.string() << "\n";
        return false;
    }
    const bool usesStackCheck = containsHeader(spec.runtimeHeaders, "trust/stack_check.hpp");
    const bool usesSync = containsHeader(spec.runtimeHeaders, "trust/trusted-cpp-sync.hpp");
    const std::string wrapper = toolchain::buildEntryMainSource(opts, usesStackCheck, usesSync, spec.entryFunctionName, spec.entryParams);
    std::ofstream output(spec.cpptPath, std::ios::app);
    if (!output) {
        trust::errs() << "error: cannot append main wrapper to '" << spec.cpptPath.string() << "'\n";
        return false;
    }
    output << "\n" << wrapper;
    return static_cast<bool>(output);
}

} // namespace

int compileProgram(Pipeline& pipeline, const PipelineOpts& opts, MapperFile inputFile) {
    if (auto cached = tryRunCached(opts)) {
        return *cached;
    }
    std::optional<PipelineResult> out = pipeline.runCppToFile(inputFile);
    if (!out || !out->cpp) {
        return 1;
    }
    EXPECT(out->semantics.has_value() && "C++ run must carry the semantic model for module units");
    Pipeline::ModuleOutputs modules = pipeline.generateModuleOutputs(out->mainModuleIndex, *out->semantics);
    if (!modules.ok) {
        return 1;
    }

    toolchain::BuildRequest spec;
    spec.cpptPath = out->cpp->path;
    spec.moduleCpptPaths = modules.cpptPaths;
    // Артефакты stdlib-модулей лежат в подкаталоге сборки; include-путь на него добавляет build.conf.
    if (opts.use_stdlib) {
        spec.moduleArtifactSubdir = std::string(kBuiltinModuleArtifactSubdir);
    }
    // Рантайм-заголовки и @[link]-библиотеки главного файла + модулей — только реально использованные.
    spec.runtimeHeaders = out->cpp->packageHeaders;
    spec.runtimeHeaders.insert(spec.runtimeHeaders.end(), modules.packageHeaders.begin(), modules.packageHeaders.end());
    spec.linkLibs = out->cpp->linkLibs;
    spec.linkLibs.insert(spec.linkLibs.end(), modules.linkLibs.begin(), modules.linkLibs.end());
    // `-l<lib>` из CLI — тот же канал линковки, что и `@[link(...)]` (единый список spec.linkLibs).
    spec.linkLibs.insert(spec.linkLibs.end(), opts.link_libs_cli.begin(), opts.link_libs_cli.end());
    // Entry-имя — единственная формула `moduleEntryIdent(logical)` (владелец — `location`).
    spec.entryFunctionName = moduleEntryIdent(pipeline.moduleLogicalName(out->mainModuleIndex));
    spec.entryParams = out->cpp->entryParams;
    // Стандарт целевого C++ — из контракта прогона (единственный источник значения, R37).
    spec.cppStandard = pipeline.targetContract().targetInfo().cpp_standard;
    // Целевое устройство — из того же контракта (R37); отражается в generated C++ build.conf.
    spec.targetDevice = pipeline.targetContract().targetInfo().device;
    spec.compileMode = opts.compile_mode;
    spec.runtimeLink = opts.runtime_link;
    spec.singleFile = opts.single_file;
    spec.verbose = opts.verbose;
    spec.compiler = opts.compiler;
    spec.compilerOptions = opts.compiler_options;
    spec.linkDirs = opts.link_dirs;
    // `-I<dir>` — не только корень поиска модулей, но и include-путь C++-сборки: легаси-заголовки
    // (`@[include("legacy.hpp")@]`) должны находиться в каталоге пользователя.
    spec.includeDirs = opts.module_paths;
    spec.syncDeadlockTimeout = opts.sync_deadlock_timeout;
    spec.outputFile = opts.output_file;

    // `-fsingle-file`: обёртка main встраивается в главный `.cppt` (транспилятор её не печатает).
    if (opts.single_file && opts.compile_mode == CompileMode::Executable && !appendSingleFileMain(spec, opts)) {
        return 1;
    }

    // `--print-link-flags`: печать разрешённых флагов линковки и выход (без компиляции). Делает
    // контракт линковки рантайма (TL-0006) машиночитаемым для внешних потребителей.
    if (opts.print_link_flags) {
        toolchain::BuildInputs linkInputs;
        std::string linkErr;
        if (!toolchain::prepareBuildInputs(spec, linkInputs, linkErr)) {
            trust::errs() << "error: " << linkErr << "\n";
            return 1;
        }
        const std::string flags = toolchain::composeLinkFlags(spec, linkInputs);
        if (!flags.empty()) {
            trust::outs() << flags << "\n";
        }
        return 0;
    }

    // `--emit-build-dir`: только материализация build-каталога (единый переносимый build.conf),
    // без компиляции/линковки — вход скачиваемого архива.
    // --emit-pkg-config / --emit-cmake / --emit-meson: print a build manifest and exit (P-6).
    if (!opts.emit_build_manifest.empty()) {
        toolchain::BuildInputs maniInputs;
        std::string maniErr;
        if (!toolchain::prepareBuildInputs(spec, maniInputs, maniErr)) {
            trust::errs() << "error: " << maniErr << "\n";
            return 1;
        }
        const std::string maniName = std::filesystem::path(opts.input_file).stem().string();
        std::string manifest;
        if (opts.emit_build_manifest == "pkg-config") {
            manifest = toolchain::composePkgConfig(maniName, spec, maniInputs);
        } else if (opts.emit_build_manifest == "cmake") {
            manifest = toolchain::composeCmakeExport(maniName, spec, maniInputs);
        } else {
            manifest = toolchain::composeMesonExport(maniName, spec, maniInputs);
        }
        trust::outs() << manifest;
        return 0;
    }

    if (opts.emit_build_dir_only) {
        toolchain::BuildInputs inputs;
        return toolchain::writeBuildFiles(spec, inputs) ? 0 : 1;
    }
    if (!toolchain::compileAndLink(spec)) {
        return 1;
    }
    if (opts.run && opts.compile_mode == CompileMode::Executable) {
        return runExecutable(runExecutablePath(opts, spec.cpptPath), opts.run_args);
    }
    return 0;
}

} // namespace trust