// Запуск make для build-каталога: выбор цели по CompileMode, окружение поиска рантайм/
// toolchain-библиотек и копирование артефакта в `-o`. build.conf/Makefile пишет `writeBuildFiles`.
#include "toolchain/build.hpp"
#include "toolchain/build/build_request.hpp"
#include "toolchain/build/link_plan.hpp"
#include "toolchain/runtime/runtime_locator.hpp"

#include "trust/default_ccache.h"
#include "utils/utils.hpp"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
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

// Значение-выключатель кэша: off/0/false/no без учёта регистра ASCII.
bool isDisabledCcacheValue(std::string_view value) {
    std::string lowered;
    lowered.reserve(value.size());
    for (const char c : value) {
        lowered.push_back(static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c));
    }
    return lowered == "off" || lowered == "0" || lowered == "false" || lowered == "no";
}

} // namespace

// TL-011: проверка записываемости кэш-каталога ccache по фактическому созданию пробного файла.
// Учитывает CCACHE_DIR → XDG_CACHE_HOME/ccache → ~/.cache/ccache. Если каталога нет — проверяем
// ближайший существующий родитель (ccache создаст каталог). Недоступность (read-only FS) → false.
bool ccacheCacheDirWritable() {
    fs::path cacheDir;
    if (const char* dir = std::getenv("CCACHE_DIR"); dir != nullptr && *dir != '\0') {
        cacheDir = dir;
    } else if (const char* xdg = std::getenv("XDG_CACHE_HOME"); xdg != nullptr && *xdg != '\0') {
        cacheDir = fs::path(xdg) / "ccache";
    } else if (const char* home = std::getenv("HOME"); home != nullptr && *home != '\0') {
        cacheDir = fs::path(home) / ".cache" / "ccache";
    } else {
        return true; // нечего проверять — не блокируем ccache
    }
    std::error_code ec;
    fs::path probeDir = fs::exists(cacheDir, ec) ? cacheDir : cacheDir.parent_path();
    while (!probeDir.empty() && !fs::exists(probeDir, ec)) {
        probeDir = probeDir.parent_path();
    }
    const fs::path probe = (probeDir.empty() ? cacheDir : probeDir) / ".trust-ccache-write-probe";
    std::ofstream out(probe, std::ios::binary | std::ios::app);
    if (!out) {
        return false;
    }
    out.close();
    std::error_code rmEc;
    fs::remove(probe, rmEc);
    return true;
}

std::string resolveCcacheLauncher(std::string_view bakedDefault) {
    // Явное выключение имеет приоритет над запечённым путём и явными путями.
    if (const char* use = std::getenv("TRUST_USE_CCACHE"); use != nullptr && *use != '\0' && isDisabledCcacheValue(use)) {
        return {};
    }
    if (const char* explicitTrust = std::getenv("TRUST_CCACHE"); explicitTrust != nullptr && *explicitTrust != '\0') {
        return std::string(explicitTrust);
    }
    if (const char* explicitCcache = std::getenv("CCACHE"); explicitCcache != nullptr && *explicitCcache != '\0') {
        return std::string(explicitCcache);
    }
    // Запечённый при сборке компилятора путь годится, только если он реально исполняем —
    // иначе перенос бинарника на машину без ccache по этому пути молча ломал бы make.
    if (!bakedDefault.empty() && utils::isExecutableFile(std::filesystem::path(std::string(bakedDefault)))) {
        // TL-011: если кэш-каталог ccache недоступен для записи (read-only CI/песочница), ccache
        // падал бы на `make` сырой ошибкой. Авто-найденный (запечённый) ccache в таком окружении
        // НЕ используем — откатываемся на прямой компилятор (сборка остаётся работоспособной).
        if (!ccacheCacheDirWritable()) {
            trust::errs() << "warning: ccache cache directory is not writable; building without ccache "
                             "(set CCACHE_DISABLE=1 to silence, or CCACHE_DIR to a writable path)\n";
            return {};
        }
        return std::string(bakedDefault);
    }
    return {};
}

bool compileAndLink(const BuildRequest& spec, std::string* outCompilerOutput, bool printRawOutput) {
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
        // ccache-обёртка для generated-сборки: путь из env/запечённого значения (resolveCcacheLauncher).
        // Оборачивается только CXX (компиляция); LD остаётся прямым компилятором (линковку не кэшируем).
        const std::string launcher = resolveCcacheLauncher(std::string_view{TRUST_DEFAULT_CCACHE});
        const std::string cxx = launcher.empty() ? spec.compiler : launcher + " " + spec.compiler;
        command += " CXX=" + shellQuote(cxx) + " LD=" + shellQuote(spec.compiler);
#ifndef _WIN32
        if (!launcher.empty()) {
            // Кросс-каталожные direct-хиты: путь/CWD источника не участвуют в хеше входа.
            // Не перетираем осознанно выставленное пользователем значение.
            ::setenv("CCACHE_NOHASHDIR", "1", /*overwrite=*/0);
        }
#endif
    }
    // Захват stderr компилятора (P3-3): диагностики маппятся на `.src` вызывающим (builddriver).
    // Исходный текст всё равно печатается пользователю ниже.
    fs::path diagnosticPath;
    if (outCompilerOutput != nullptr) {
        diagnosticPath = buildDir / "trust-build-diagnostics.log";
        command += " 2>" + shellQuote(diagnosticPath.string());
    }
    if (spec.verbose) {
        trust::errs() << "info: running: " << command << "\n";
    }
    const int status = std::system(command.c_str());
    if (outCompilerOutput != nullptr) {
        std::ifstream diagFile(diagnosticPath, std::ios::binary);
        if (diagFile) {
            *outCompilerOutput = std::string(std::istreambuf_iterator<char>(diagFile), std::istreambuf_iterator<char>());
        }
        std::error_code rmEc;
        fs::remove(diagnosticPath, rmEc);
        if (printRawOutput && !outCompilerOutput->empty()) {
            trust::errs() << *outCompilerOutput;
            if (outCompilerOutput->back() != '\n') {
                trust::errs() << '\n';
            }
        }
    }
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

bool compilerSupportsJsonDiagnostics(std::string_view compiler) {
    if (compiler.empty()) {
        return false;
    }
    // `-fdiagnostics-format=json` есть у GCC (>=14); clang отвергает значение 'json'.
    // Проба на пустой TU: поддерживающий компилятор печатает `[]` и возвращает 0; clang/старый
    // компилятор возвращает ненулевой код с сообщением об опции.
    const std::string command = shellQuote(std::string(compiler)) + " -fdiagnostics-format=json -fsyntax-only -x c++ /dev/null >/dev/null 2>&1";
    const int status = std::system(command.c_str());
#ifndef _WIN32
    return status != -1 && WIFEXITED(status) && WEXITSTATUS(status) == 0;
#else
    return status == 0;
#endif
}

bool compilerSupportsSarifDiagnostics(std::string_view compiler) {
    if (compiler.empty()) {
        return false;
    }
    // `-fdiagnostics-format=sarif` есть у clang; GCC принимает только `sarif-stderr`/`sarif-file`.
    // Та же проба на пустой TU: clang печатает пустой SARIF и возвращает 0.
    const std::string command = shellQuote(std::string(compiler)) + " -fdiagnostics-format=sarif -fsyntax-only -x c++ /dev/null >/dev/null 2>&1";
    const int status = std::system(command.c_str());
#ifndef _WIN32
    return status != -1 && WIFEXITED(status) && WEXITSTATUS(status) == 0;
#else
    return status == 0;
#endif
}

void prepareRunEnvironment() {
    // Разделяемые toolchain-библиотеки (плагины, shared-рантайм) находятся РЯДОМ с trust:
    // без подготовки пути загрузчика запуск падает и на кеш-пути --run (компиляции нет).
    prependToolchainLibraryPath();
}

} // namespace trust::toolchain