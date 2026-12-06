// Запуск make для build-каталога: выбор цели по CompileMode, окружение поиска рантайм/
// toolchain-библиотек и копирование артефакта в `-o`. build.conf/Makefile пишет `writeBuildFiles`.
#include "toolchain/build.hpp"
#include "toolchain/build/build_request.hpp"
#include "toolchain/build/link_plan.hpp"
#include "toolchain/runtime/runtime_locator.hpp"

#include "utils/utils.hpp"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <system_error>
#include <vector>

#ifndef _WIN32
#include <unistd.h>
#endif

namespace trust::toolchain {

namespace {

namespace fs = std::filesystem;

/// Make-цель режима компиляции: единый источник — X-макрос модели опций (`driver/options.hpp`).
std::string makeTargetForMode(CompileMode mode) {
    switch (mode) {
#define TRUST_COMPILE_MODE_TARGET(mode_name, make_target) \
    case CompileMode::mode_name:                          \
        return make_target;
        TRUST_COMPILE_MODE_TARGETS(TRUST_COMPILE_MODE_TARGET)
#undef TRUST_COMPILE_MODE_TARGET
    }
    return "executable";
}

std::string shellQuote(const std::string& value) {
    std::string quoted = "'";
    for (const char c : value) {
        if (c == '\'') {
            quoted += "'\\''";
            continue;
        }
        quoted += c;
    }
    quoted += "'";
    return quoted;
}

/// Временный каталог lib-симлинков рантайм-библиотеки (RAII: build-каталог не загрязняется).
struct RuntimeLibDirGuard {
    fs::path dir;
    ~RuntimeLibDirGuard() {
        if (!dir.empty()) {
            std::error_code ec;
            fs::remove_all(dir, ec);
        }
    }
};

void prependEnvPath(const char* name, const std::string& dir) {
    if (const char* current = std::getenv(name)) {
        const std::string value = dir + ":" + current;
        ::setenv(name, value.c_str(), 1);
    } else {
        ::setenv(name, dir.c_str(), 1);
    }
}

/// Артефакт по режиму компиляции (при отсутствии `-o` лежит в build-каталоге).
fs::path defaultArtifactPath(const BuildRequest& spec) {
    const fs::path buildDir = spec.cpptPath.parent_path();
    const fs::path basename = spec.cpptPath.stem();
    switch (spec.compileMode) {
    case CompileMode::ObjectFile:
        return buildDir / (basename.string() + ".o");
    case CompileMode::StaticLib:
        return buildDir / (basename.string() + ".a");
    case CompileMode::SharedLib:
        return buildDir / (basename.string() + ".so");
    case CompileMode::Executable:
        return buildDir / basename;
    }
    return buildDir / basename;
}

} // namespace
bool compileAndLink(const BuildRequest& spec) {
    BuildInputs inputs;
    if (!writeBuildFiles(spec, inputs)) {
        return false;
    }
    const fs::path buildDir = spec.cpptPath.parent_path();

    // LIBRARY_PATH: `-l<name>` из kind=toolchain должен резолвиться линкером. Рантайм-библиотека
    // называется trust-runtime.a/.so (без lib-префикса), поэтому для неё создаётся lib-симлинк
    // во временном каталоге; он не попадает в build-каталог/архив.
    RuntimeLibDirGuard runtimeGuard;
    std::vector<fs::path> libraryDirs;
    bool runtimeLinked = false;
    // `.so`-артефакт нельзя линковать с non-PIC статическим рантаймом: для `--shared-lib` и
    // `--link-runtime shared` берём PIC shared-runtime (trust-runtime.so), а не trust-runtime.a.
    const bool useSharedRuntime = spec.runtimeLink == RuntimeLink::Shared || spec.compileMode == CompileMode::SharedLib;
    for (const std::string& lib : inputs.linkPlan.libs) {
        if (lib.rfind("-l", 0) != 0 || lib.size() <= 2) {
            continue;
        }
        const std::string name = lib.substr(2);
        // Рантайм: при shared-режиме `-ltrust-runtime` должен резолвиться в `.so` (PIC), иначе
        // создание `.so`/использование shared-рантайма падает на relocation.
        const fs::path located = (name == "trust-runtime" && useSharedRuntime) ? locateRuntimeLibrary(RuntimeLink::Shared) : locateToolchainLibrary(name);
        if (located.empty()) {
            continue; // системная библиотека: поиск линкера
        }
        runtimeLinked = runtimeLinked || name == "trust-runtime";
        if (located.filename().string().rfind("lib", 0) == 0) {
            libraryDirs.push_back(located.parent_path());
            continue;
        }
#ifndef _WIN32
        if (runtimeGuard.dir.empty()) {
            char tmpl[] = "/tmp/trust-libs-XXXXXX";
            char* created = ::mkdtemp(tmpl);
            if (created == nullptr) {
                trust::errs() << "error: cannot create temporary library directory\n";
                return false;
            }
            runtimeGuard.dir = fs::path(created);
        }
        const fs::path link = runtimeGuard.dir / ("lib" + located.filename().string());
        std::error_code symlinkEc;
        fs::create_symlink(located, link, symlinkEc);
        if (symlinkEc) {
            trust::errs() << "error: cannot link toolchain library '" << located << "': " << symlinkEc.message() << "\n";
            return false;
        }
        libraryDirs.push_back(runtimeGuard.dir);
#endif
    }
    for (const fs::path& dir : libraryDirs) {
        prependEnvPath("LIBRARY_PATH", dir.string());
        // Каталоги toolchain-плагинов (напр. libtrust_tensor.so) должны быть видны загрузчику
        // при `--run`: программа запускается в этом же процессе после make.
        prependEnvPath("LD_LIBRARY_PATH", dir.string());
    }
    if (runtimeLinked && useSharedRuntime) {
        const fs::path runtime = locateRuntimeLibrary(RuntimeLink::Shared);
        if (!runtime.empty()) {
            prependEnvPath("LD_LIBRARY_PATH", runtime.parent_path().string());
        }
    }

    const std::string target = makeTargetForMode(spec.compileMode);
    std::string command = "make -C " + shellQuote(buildDir.string()) + " -f Makefile " + target;
    // build.conf единый (без путей): компилятор передаётся командной строкой make.
    if (!spec.compiler.empty()) {
        command += " CXX=" + shellQuote(spec.compiler) + " LD=" + shellQuote(spec.compiler);
    }
    if (spec.verbose) {
        trust::errs() << "info: running: " << command << "\n";
    }
    const int status = std::system(command.c_str());
    if (status != 0) {
        trust::errs() << "error: make " << target << " failed (exit code " << status << ")\n";
        return false;
    }
    if (spec.verbose) {
        trust::errs() << "info: make " << target << " succeeded\n";
    }

    if (!spec.outputFile.empty()) {
        const fs::path artifact = defaultArtifactPath(spec);
        if (fs::path(spec.outputFile) != artifact) {
            std::error_code ec;
            fs::copy_file(artifact, spec.outputFile, fs::copy_options::overwrite_existing, ec);
            if (ec) {
                trust::errs() << "error: failed to copy artifact to " << spec.outputFile << ": " << ec.message() << "\n";
                return false;
            }
            if (spec.verbose) {
                trust::errs() << "info: artifact copied to " << spec.outputFile << "\n";
            }
        }
    }
    return true;
}

void prepareRunEnvironment() {
    // Разделяемые toolchain-библиотеки (плагины, shared-рантайм) находятся РЯДОМ с trust:
    // без подготовки пути загрузчика запуск падает и на кеш-пути --run (компиляции нет).
    prependToolchainLibraryPath();
}

} // namespace trust::toolchain