// Генерация build-каталога сгенерированной программы: входы сборки (заголовки + LinkPlan),
// build.conf (чистая функция), Makefile/_main.cppt/LICENSE. Без компиляции (она — `compile.cpp`).
#include "toolchain/build.hpp"
#include "toolchain/build/build_request.hpp"
#include "toolchain/build/link_plan.hpp"
#include "toolchain/makefile_build.hpp"
#include "toolchain/runtime/runtime_locator.hpp"

#include "package/manifest.hpp"
#include "package/package.hpp"
#include "location/module_name.hpp"
#include "trust/version.h"
#include "utils/hash.hpp"
#include "utils/utils.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <optional>
#include <sstream>
#include <string>
#include <system_error>
#include <vector>

namespace trust::toolchain {

namespace {

namespace fs = std::filesystem;

// Лицензия вкомпилирована в компилятор (CMake доводит ассет до byte-списка `license.inc`):
// копия кладётся в каждый build-каталог, поэтому архив `--emit-build-dir` самодостаточен.
constexpr char kEmbeddedLicense[] = {
#include "toolchain/license.inc"
    , 0};

bool hasHeader(const std::vector<std::string>& headers, std::string_view header) {
    return std::find(headers.begin(), headers.end(), header) != headers.end();
}

void appendUnique(std::vector<std::string>& values, std::string value) {
    if (std::find(values.begin(), values.end(), value) == values.end()) {
        values.push_back(std::move(value));
    }
}

// Нативные библиотеки линковки: `LinkPlan::libs` + `-lpthread` при включённом stack-check.
// Единственный источник проекции libs (общий для build.conf и `--print-link-flags`).
std::vector<std::string> resolvedNativeLibs(const BuildRequest& spec, const BuildInputs& inputs) {
    std::vector<std::string> libs = inputs.linkPlan.libs;
    if (hasHeader(spec.runtimeHeaders, "trust/stack_check.hpp")) {
        appendUnique(libs, "-lpthread");
    }
    return libs;
}

// Библиотеки для ВНЕШНЕГО линкера (манифесты/`--print-link-flags`): toolchain-библиотека (в т.ч.
// `trust-runtime`, чьи файлы лежат БЕЗ `lib`-префикса) резолвится в конкретный файл, а не в
// `-l<name>` — иначе `-ltrust-runtime` не находится у внешнего потребителя. Системные библиотеки
// (не найдены в toolchain) остаются `-l<name>`.
std::vector<std::string> externalLinkLibs(const BuildRequest& spec, const BuildInputs& inputs) {
    std::vector<std::string> out;
    for (const std::string& lib : resolvedNativeLibs(spec, inputs)) {
        if (lib.rfind("-l", 0) == 0 && lib.size() > 2) {
            const std::filesystem::path located = locateToolchainLibrary(lib.substr(2));
            if (!located.empty()) {
                out.push_back(located.generic_string());
                continue;
            }
        }
        out.push_back(lib);
    }
    return out;
}

// Распаковка архива пакета в каталог сборки с маркером MD5 (повторная сборка не распаковывает).
// Имя/раскладка принадлежат манифесту пакета; здесь — только материализация в build-каталог.
bool ensureExtractedArchive(const fs::path& archive, const fs::path& dest, std::string& out_error) {
    const auto archiveMd5 = utils::md5HexFile(archive);
    if (!archiveMd5) {
        out_error = "cannot hash package archive '" + archive.string() + "'";
        return false;
    }
    constexpr std::string_view kMarker = ".trust-archive-md5";
    std::error_code ec;
    bool valid = false;
    if (fs::is_directory(dest, ec)) {
        std::ifstream marker(dest / std::string(kMarker), std::ios::binary);
        std::string cached;
        valid = static_cast<bool>(marker) && std::getline(marker, cached) && cached == *archiveMd5;
    }
    if (!valid) {
        fs::remove_all(dest, ec);
    }
    if (!fs::is_directory(dest, ec)) {
        std::string extractError;
        if (!extractAndVerifyPackage(archive, dest, extractError)) {
            out_error = "cannot extract package '" + archive.string() + "': " + extractError;
            return false;
        }
        std::ofstream marker(dest / std::string(kMarker), std::ios::binary | std::ios::trunc);
        if (!marker) {
            out_error = "cannot write package cache marker in '" + dest.string() + "'";
            return false;
        }
        marker << *archiveMd5 << "\n";
    }
    return true;
}

// Копирование дерева `from` в `to` с сохранением подкаталогов.
bool copyTree(const fs::path& from, const fs::path& to, std::string& out_error) {
    std::error_code ec;
    fs::create_directories(to, ec);
    const fs::recursive_directory_iterator end;
    for (fs::recursive_directory_iterator it(from, fs::directory_options::skip_permission_denied, ec); it != end; it.increment(ec)) {
        if (ec) {
            out_error = "cannot scan stdlib C++ headers '" + from.string() + "'";
            return false;
        }
        const fs::path rel = fs::relative(it->path(), from, ec);
        const fs::path dst = to / rel;
        if (it->is_directory(ec)) {
            fs::create_directories(dst, ec);
        } else if (it->is_regular_file(ec)) {
            fs::create_directories(dst.parent_path(), ec);
            fs::copy_file(it->path(), dst, fs::copy_options::overwrite_existing, ec);
        }
        if (ec) {
            out_error = "cannot materialize stdlib C++ headers into '" + dst.string() + "'";
            return false;
        }
    }
    return true;
}

// Материализация в каталог сборки ТОЛЬКО C++-слоя stdlib (заголовки `include/**` + манифест
// `trust.toml`) из проверенной кэш-записи. Тела модулей сведены в `stdlib.cppt`, а TrustLang-исходники
// загрузчик читает из той же кэш-записи (`ensureStdlibCacheEntry`), поэтому `.src` в build-каталоге не
// нужны — дерево пакета не дублируется. Маркер (имя записи = MD5 архива) пропускает повтор.
bool materializeStdlibHeaders(const fs::path& cacheEntry, const fs::path& dest, std::string& out_error) {
    constexpr std::string_view kMarker = ".trust-stdlib-md5";
    const std::string marker = cacheEntry.filename().string();
    std::error_code ec;
    if (fs::is_directory(dest, ec)) {
        std::ifstream existing(dest / std::string(kMarker), std::ios::binary);
        std::string cached;
        if (static_cast<bool>(existing) && std::getline(existing, cached) && cached == marker) {
            return true;
        }
    }
    // Прежняя раскладка (полная распаковка) могла оставить `.src` — пересоздаём каталог.
    fs::remove_all(dest, ec);
    fs::create_directories(dest, ec);
    if (ec) {
        out_error = "cannot create stdlib build directory '" + dest.string() + "'";
        return false;
    }
    if (!copyTree(cacheEntry / "include", dest / "include", out_error)) {
        return false;
    }
    fs::copy_file(cacheEntry / std::string(PackageManifest::kFileName), dest / std::string(PackageManifest::kFileName), fs::copy_options::overwrite_existing,
                  ec);
    if (ec) {
        out_error = "cannot materialize stdlib manifest into '" + dest.string() + "'";
        return false;
    }
    std::ofstream markerFile(dest / std::string(kMarker), std::ios::binary | std::ios::trunc);
    if (markerFile) {
        markerFile << marker << "\n";
    }
    return true;
}

// Рантайм-заголовок вкомпилирован в trust-runtime ELF-секцией с именем пути заголовка.
// Извлекаем его в build-каталог (только реально использованные, не всю библиотеку).
bool tryExtractRuntimeHeader(const std::string& headerPath, const fs::path& buildDir, RuntimeLink link, std::string& out_error) {
    const fs::path libPath = locateRuntimeLibrary(link);
    if (libPath.empty()) {
        out_error = "cannot locate trust-runtime library (" + runtimeLibraryFileName(link).string() + "; set LD_LIBRARY_PATH or run from the build directory)";
        return false;
    }
    auto section = utils::readSectionFromLibrary(libPath.string(), headerPath);
    if (!section) {
        return false; // заголовок не принадлежит рантайм-библиотеке (пакетный заголовок)
    }
    while (!section->empty() && section->back() == '\0') {
        section->pop_back(); // хвостовой NUL добавлен #embed
    }
    const fs::path outPath = buildDir / headerPath;
    std::error_code ec;
    fs::create_directories(outPath.parent_path(), ec);
    std::ofstream ofs(outPath, std::ios::binary);
    if (!ofs) {
        out_error = "cannot write runtime header '" + outPath.string() + "'";
        return false;
    }
    ofs.write(reinterpret_cast<const char*>(section->data()), static_cast<std::streamsize>(section->size()));
    if (!ofs) {
        out_error = "cannot write runtime header '" + outPath.string() + "'";
        return false;
    }
    return true;
}

} // namespace

namespace {

/// Вызов entry с верхнеуровневой обработкой исключений: runtime-ошибка (например, недоступный
/// вычислитель тензора) печатается в stderr и даёт код возврата 1, а не SIGABRT/core dump.
std::string guardedEntryCall(const std::string& call) {
    return "    try {\n"
           "        return " +
           call +
           ";\n"
           "    } catch (const std::exception& e) {\n"
           "        std::fputs(e.what(), stderr);\n"
           "        std::fputc('\\n', stderr);\n"
           "        return 1;\n"
           "    } catch (...) {\n"
           "        std::fputs(\"unhandled exception\\n\", stderr);\n"
           "        return 1;\n"
           "    }\n";
}

} // namespace

// Main-обёртка многофайлового пути (`_main.cppt`). В single-file режиме обёртка встроена
// в главный `.cppt` транспилятором, поэтому функция вызывается только для многофайловой сборки.
std::string buildEntryMainSource(const PipelineOpts& opts, bool usesStackCheck, bool usesSync, const std::string& entry_func_name,
                                 const std::string& entry_params) {
    std::string s;
    // Контроль переполнения стека: TLS `info` (границы стека потока) определяется в ЕДИНСТВЕННОЙ
    // TU программы - здесь (по контракту stack_check.hpp).
    if (usesStackCheck) {
        s += "#include \"trust/stack_check.hpp\"\n";
        s += "const thread_local trust::stack_check trust::stack_check::info;\n\n";
    }
    if (entry_params.empty()) {
        s += "extern int " + entry_func_name + "();\n\n";
        // Системные опции `--trust:tensor-device=…` / `--trust:tensor-provider=…` обрабатываются ДО
        // вызова программы (выставляют TRUST_TENSOR_DEVICE / TRUST_TENSOR_PROVIDER для рантайма); в
        // саму программу не попадают. Entry без параметров прочие аргументы не читает.
        // Справка `--trust:help` живёт в лёгком `trust/runtime_help.hpp` (без Dict/Any) — ветвь без
        // аргументов НЕ тянет `args.hpp` -> `dict.hpp` -> `any.hpp` (C++17), сохраняя низкий floor ([target.executability]).
        s += "#include \"trust/runtime_help.hpp\"\n";
        s += "#include <cstdlib>\n";
        s += "#include <cstring>\n";
        s += "#include <cstdio>\n";
        s += "#include <exception>\n";
        s += "int main(int argc, char* argv[]) {\n";
        s += "    static const char kHelp[] = \"--trust:help\";\n";
        s += "    static const char kTensorDevicePrefix[] = \"--trust:tensor-device=\";\n";
        s += "    static const char kTensorProviderPrefix[] = \"--trust:tensor-provider=\";\n";
        s += "    static const char kTensorPathPrefix[] = \"--trust:tensor-path=\";\n";
        s += "    for (int i = 1; i < argc; ++i) {\n";
        s += "        if (std::strncmp(argv[i], kHelp, sizeof(kHelp) - 1) == 0) {\n";
        s += "            trust::runtime::printRuntimeHelp();\n";
        s += "            return 0;\n";
        s += "        } else if (std::strcmp(argv[i], \"-h\") == 0 || std::strcmp(argv[i], \"--help\") == 0) {\n";
        s += "            trust::runtime::printRuntimeHelp();\n";
        s += "        } else if (std::strncmp(argv[i], kTensorDevicePrefix, sizeof(kTensorDevicePrefix) - 1) == 0) {\n";
        s += "            ::setenv(\"TRUST_TENSOR_DEVICE\", argv[i] + (sizeof(kTensorDevicePrefix) - 1), 1);\n";
        s += "        } else if (std::strncmp(argv[i], kTensorProviderPrefix, sizeof(kTensorProviderPrefix) - 1) == 0) {\n";
        s += "            ::setenv(\"TRUST_TENSOR_PROVIDER\", argv[i] + (sizeof(kTensorProviderPrefix) - 1), 1);\n";
        s += "        } else if (std::strncmp(argv[i], kTensorPathPrefix, sizeof(kTensorPathPrefix) - 1) == 0) {\n";
        s += "            ::setenv(\"TRUST_TENSOR_PATH\", argv[i] + (sizeof(kTensorPathPrefix) - 1), 1);\n";
        s += "        }\n";
        s += "    }\n";
        s += guardedEntryCall(entry_func_name + "()");
        s += "}\n";
    } else {
        // Entry с параметрами: обёртка отделяет аргументы среды по префиксу "--trust:" и передаёт
        // в entry словари (argv, args). Entry без параметров — `int main()`, без аргументов.
        s += "#include \"trust/args.hpp\"\n";
        s += "#include <cstdio>\n";
        s += "#include <cstring>\n";
        s += "#include <exception>\n";
        if (usesSync) {
            s += "#include \"trust/trusted-cpp-sync.hpp\"\n";
        }
        s += "extern int " + entry_func_name + "(" + entry_params + ");\n\n";
        s += "int main(int argc, char* argv[]) {\n";
        // `-h`/`--help`: печатаем секцию системных опций `--trust:` ПЕРЕД обычной обработкой, чтобы
        // собственная справка программы (если она реагирует на эти флаги) шла следом. Аргументы при
        // этом не съедаются: программе `-h`/`--help` передаются как обычно.
        s += "    for (int i = 1; i < argc; ++i) {\n";
        s += "        if (std::strcmp(argv[i], \"-h\") == 0 || std::strcmp(argv[i], \"--help\") == 0) {\n";
        s += "            trust::runtime::printRuntimeHelp();\n";
        s += "            break;\n";
        s += "        }\n";
        s += "    }\n";
        s += "    auto trust_parsed = trust::runtime::parseArgs(argc, argv, \"--trust:\");\n";
        if (usesSync) {
            // Compile-time дефолт детектора (-fsync-deadlock=...) — до системной опции среды,
            // чтобы --trust:fsync-deadlock=... на старте программы перекрыл его.
            if (!opts.sync_deadlock_timeout.empty()) {
                s += "    trust::runtime::setSyncDeadlockFromString(\"" + opts.sync_deadlock_timeout + "\");\n";
            }
            s += "    trust::runtime::applySystemEnv(trust_parsed.env);\n";
        }
        s += "    trust::runtime::applySystemOptions(trust_parsed.env);\n";
        s += guardedEntryCall(entry_func_name + "(trust_parsed.argv, trust_parsed.args)");
        s += "}\n";
    }
    return s;
}
namespace {

// ASCII-апперкейс для макроса целевого устройства (значения латинские: cpu|gpu).
std::string upperAscii(std::string value) {
    for (char& c : value) {
        if (c >= 'a' && c <= 'z') {
            c = static_cast<char>(c - 'a' + 'A');
        }
    }
    return value;
}

std::string relativeToBuildDir(const std::filesystem::path& path, const std::filesystem::path& buildDir) {
    std::error_code ec;
    const std::filesystem::path rel = std::filesystem::relative(path, buildDir, ec);
    return ec ? path.generic_string() : rel.generic_string();
}

// Заголовок пакета, не принадлежащий рантайм-библиотеке: ищется в распакованном stdlib и
// provider-пакетах. Найденный каталог (или его `include`) становится include-путём сборки.
bool resolveHeaderInclude(const BuildInputs& inputs, const std::filesystem::path& buildDir, std::string_view header, std::vector<std::string>& includes) {
    auto tryDir = [&](const std::filesystem::path& dir) {
        std::error_code ec;
        if (!std::filesystem::is_regular_file(dir / std::filesystem::path(std::string(header)), ec)) {
            return false;
        }
        appendUnique(includes, relativeToBuildDir(dir, buildDir));
        return true;
    };
    if (!inputs.stdlibDir.empty() && (tryDir(inputs.stdlibDir / "include") || tryDir(inputs.stdlibDir))) {
        return true;
    }
    std::error_code ec;
    for (const std::filesystem::directory_entry& entry : std::filesystem::directory_iterator(inputs.packagesDir, ec)) {
        if (ec) {
            break;
        }
        std::error_code entryEc;
        if (entry.is_directory(entryEc) && (tryDir(entry.path() / "include") || tryDir(entry.path()))) {
            return true;
        }
    }
    return false;
}

} // namespace

bool prepareBuildInputs(const BuildRequest& spec, BuildInputs& out, std::string& out_error) {
    out = BuildInputs{};
    out_error.clear();
    const fs::path buildDir = spec.cpptPath.parent_path();
    out.packagesDir = buildDir / "packages";
    // Линковочный контракт и C++-заголовки stdlib материализуются в каталог сборки ВСЕГДА:
    // `--no-stdlib` отключает модули, но объявленный `@[include("@stdlib/...")@]` всё равно
    // требует доставки заголовка. В build-каталог выкладывается ТОЛЬКО C++-слой stdlib
    // (заголовки + манифест) из проверенной кэш-записи: тела модулей сведены в `stdlib.cppt`,
    // а TrustLang-исходники загрузчик читает из той же кэш-записи. Архив переносим: абсолютные
    // пути не запекаются.
    {
        const std::optional<fs::path> archive = locateResourcePackage("stdlib");
        if (!archive) {
            out_error = "standard library package 'stdlib.trust' is not available in the toolchain resource directory";
            return false;
        }
        out.stdlibDir = buildDir / std::string(kStdlibSubdir);
        std::string cacheError;
        const std::optional<fs::path> cache = ensureStdlibCacheEntry(cacheError);
        if (cache) {
            if (!materializeStdlibHeaders(*cache, out.stdlibDir, out_error)) {
                return false;
            }
        } else if (!cacheError.empty()) {
            out_error = "cannot prepare standard library: " + cacheError;
            return false;
        } else if (!ensureExtractedArchive(*archive, out.stdlibDir, out_error)) {
            // Кэш недоступен (нет XDG/HOME): запасной путь — полная распаковка архива.
            return false;
        }
    }

    // Заголовки: использованные кодом + синтетические зависимости обёртки main.
    std::vector<std::string> headers = spec.runtimeHeaders;
    if (!spec.entryParams.empty()) {
        appendUnique(headers, "trust/args.hpp");
    }

    LinkPlan plan;
    if (!resolveLinkPlan(buildDir, out.stdlibDir, headers, spec.linkLibs, plan, out_error)) {
        return false;
    }
    out.linkPlan = std::move(plan);
    // Распакованные пакеты целиком доступны компилятору: заголовок мог быть подключён
    // объявлением `@[include("...")@]` без правила `[[link.headers]]` (тогда в LinkPlan его нет).
    {
        std::error_code ec;
        for (const fs::directory_entry& entry : fs::directory_iterator(out.packagesDir, ec)) {
            if (ec) {
                break;
            }
            std::error_code entryEc;
            if (!entry.is_directory(entryEc)) {
                continue;
            }
            const std::string rel = relativeToBuildDir(entry.path(), buildDir);
            appendUnique(out.linkPlan.includes, rel);
            if (fs::is_directory(entry.path() / "include", entryEc)) {
                appendUnique(out.linkPlan.includes, rel + "/include");
            }
        }
    }

    // Рантайм-заголовки извлекаются из библиотеки; пакетные обязаны существовать в распакованных
    // пакетах — отсутствие заголовка делает build.conf некомпилируемым, поэтому это ошибка.
    for (const std::string& header : headers) {
        std::string extractError;
        if (tryExtractRuntimeHeader(header, buildDir, spec.runtimeLink, extractError)) {
            out.headers.push_back(header);
            continue;
        }
        if (resolveHeaderInclude(out, buildDir, header, out.linkPlan.includes)) {
            continue;
        }
        out_error = "unresolved C++ header '" + header + "' (not in trust-runtime, stdlib or provider packages)";
        return false;
    }

    for (const std::string& source : out.linkPlan.sources) {
        std::error_code ec;
        if (!fs::is_regular_file(buildDir / source, ec)) {
            out_error = "package source '" + source + "' is missing from the build directory";
            return false;
        }
    }
    return true;
}
std::string composeBuildConf(const BuildRequest& spec, const BuildInputs& inputs, const std::filesystem::path& main_cppt_path) {
    const fs::path buildDir = spec.cpptPath.parent_path();
    const std::string cpptName = spec.cpptPath.filename().string();
    const auto sourceHash = utils::md5HexFile(spec.cpptPath);

    std::string conf;
    conf += "# build.conf - generated by trust pipeline\n";
    conf += "# Platform-specific build configuration.\n";
    conf += "# Override any variable below by editing this file or passing\n";
    conf += "# via environment variables (e.g., CXX=clang++ make ...).\n";
    conf += "# NOTE: No leading whitespace - Makefile's include requires it.\n\n";
    conf += "# Build metadata\n";
    // Дата, а не секунды ([determinism.reproducibility]): повторная сборка неизменного кода даёт байт-идентичный build.conf,
    // иначе ccache/детерминизм артефактов ломаются.
    conf += "# Date:       " + utils::currentDate() + "\n";
    conf += "# Version:    " + std::string(TRUST_VERSION) + "\n";
    conf += "# Source:     " + cpptName + "\n";
    conf += "# Source hash:" + (sourceHash ? *sourceHash : std::string("error")) + "\n\n";
    conf += "# Source files\n";
    conf += "SRC       := " + cpptName + "\n";
    if (!main_cppt_path.empty()) {
        conf += "SRC_MAIN  := " + main_cppt_path.filename().string() + "\n";
    }
    if (!spec.moduleCpptPaths.empty()) {
        conf += "SRC_MODULES :=";
        for (const fs::path& module : spec.moduleCpptPaths) {
            // Пути относительны каталога сборки: stdlib-модули лежат в подкаталоге (напр. `builtin/x.cppt`),
            // user-модули — в корне. Абсолютные пути в переносимый build.conf не запекаются.
            conf += " " + relativeToBuildDir(module, buildDir);
        }
        conf += "\n";
    }
    if (!inputs.linkPlan.sources.empty()) {
        conf += "SRC_PACKAGES :=";
        for (const std::string& source : inputs.linkPlan.sources) {
            conf += " " + source;
        }
        conf += "\n";
    }
    conf += "\n# Compiler and linker\n";
    conf += "AR        := ar\n";
    conf += "RM        := rm -f\n\n";
    conf += "# Compiler and linker flags\n";
    // Единый переносимый build.conf: без абсолютных путей. Рантайм-заголовки извлекаются в
    // каталог сборки, поэтому `-I.` достаточно для `#include "trust/..."`.
    conf += "CXXFLAGS += -I.\n";
    // Стандарт целевого C++ — из TargetContract (единственный источник значения, [target.facts-owner]).
    conf += "CXXFLAGS += -std=" + spec.cppStandard + "\n";
    // Целевое устройство ([target.facts-owner]): не-default отражается в generated C++ макросом, который читает
    // реализация типа/провайдера (напр. tensor). `cpu` — default, define не эмитится, чтобы
    // существующие артефакты оставались байт-идентичными ([determinism.reproducibility]).
    if (!spec.targetDevice.empty() && spec.targetDevice != "cpu") {
        conf += "CXXFLAGS += -DTRUST_TARGET_DEVICE_" + upperAscii(spec.targetDevice) + "\n";
    }
    // Раскладка stdlib фиксирована манифестом пакета: заголовки лежат в stdlib/include/*.
    std::vector<std::string> includeDirs;
    // Пользовательские `-I<dir>` (легаси-заголовки) — первыми, чтобы каталоги проекта имели
    // приоритет над stdlib. Пути даются относительно каталога сборки: make исполняется там.
    for (const std::string& include : spec.includeDirs) {
        appendUnique(includeDirs, relativeToBuildDir(include, buildDir));
    }
    if (!inputs.stdlibDir.empty()) {
        for (const std::string& include : {"stdlib", "stdlib/include", "stdlib/include/stdlib"}) {
            appendUnique(includeDirs, include);
        }
    }
    for (const std::string& include : inputs.linkPlan.includes) {
        appendUnique(includeDirs, include);
    }
    for (const std::string& include : includeDirs) {
        conf += "CXXFLAGS += -I" + include + "\n";
    }
    conf += "ARFLAGS   := rcs\n\n";
    if (!spec.compilerOptions.empty()) {
        conf += "# User-supplied options\n";
        conf += "CXXFLAGS += " + spec.compilerOptions + "\n";
        conf += "LDFLAGS  += " + spec.compilerOptions + "\n";
    }
    // Нативные библиотеки: контракт пакетов ([[artifact]]/[[link.headers]]) + `@[link(...)@]`.
    if (!spec.linkDirs.empty()) {
        conf += "\n# Library search paths (-L<dir>)\n";
        conf += "LDFLAGS  += ";
        for (std::size_t i = 0; i < spec.linkDirs.size(); ++i) {
            // Как и -I: путь отсчитывается от каталога сборки (make исполняется там), поэтому
            // относительный `-L` нормализуется тем же способом, что include-пути.
            conf += (i > 0 ? " " : "") + std::string("-L") + relativeToBuildDir(spec.linkDirs[i], buildDir);
        }
        conf += "\n";
    }
    if (!inputs.linkPlan.linkOptions.empty()) {
        conf += "\n# Link options (compile + link)\n";
        conf += "CXXFLAGS += ";
        for (std::size_t i = 0; i < inputs.linkPlan.linkOptions.size(); ++i) {
            conf += (i > 0 ? " " : "") + inputs.linkPlan.linkOptions[i];
        }
        conf += "\nLDFLAGS  += ";
        for (std::size_t i = 0; i < inputs.linkPlan.linkOptions.size(); ++i) {
            conf += (i > 0 ? " " : "") + inputs.linkPlan.linkOptions[i];
        }
        conf += "\n";
    }
    // Контроль переполнения стека: секции .stack_sizes и границы стека потока требуют pthread.
    const bool usesStackCheck = hasHeader(spec.runtimeHeaders, "trust/stack_check.hpp");
    if (usesStackCheck) {
        conf += "CXXFLAGS += -fstack-size-section\n";
    }
    std::vector<std::string> libs = resolvedNativeLibs(spec, inputs);
    const bool linksAtLinkStep = spec.compileMode == CompileMode::Executable || spec.compileMode == CompileMode::SharedLib;
    if (!libs.empty() && linksAtLinkStep) {
        conf += "\n# Native libraries (@[link(...)@] and [[artifact]])\n";
        conf += "LIBS     += ";
        for (std::size_t i = 0; i < libs.size(); ++i) {
            conf += (i > 0 ? " " : "") + libs[i];
        }
        conf += "\n";
    }
    (void)buildDir;
    return conf;
}
std::string composeLinkFlags(const BuildRequest& spec, const BuildInputs& inputs) {
    std::string flags;
    auto add = [&flags](const std::string& flag) {
        if (flag.empty()) {
            return;
        }
        if (!flags.empty()) {
            flags += ' ';
        }
        flags += flag;
    };
    for (const std::string& dir : spec.linkDirs) {
        add("-L" + dir);
    }
    for (const std::string& lib : externalLinkLibs(spec, inputs)) {
        add(lib);
    }
    for (const std::string& opt : inputs.linkPlan.linkOptions) {
        add(opt);
    }
    return flags;
}
namespace {

/// Абсолютный путь include-каталога манифеста: пользовательские `-I` относительно CWD вызова,
/// package-relative (`linkPlan.includes`) — относительно каталога сборки.
std::vector<std::string> manifestIncludeDirs(const BuildRequest& spec, const BuildInputs& inputs) {
    std::vector<std::string> out;
    const fs::path buildDir = fs::absolute(spec.cpptPath.parent_path());
    const auto add = [&out](fs::path path) {
        const std::string text = fs::absolute(path).lexically_normal().generic_string();
        if (std::find(out.begin(), out.end(), text) == out.end()) {
            out.push_back(text);
        }
    };
    for (const std::string& inc : spec.includeDirs) {
        if (!inc.empty()) {
            add(fs::path(inc));
        }
    }
    for (const std::string& inc : inputs.linkPlan.includes) {
        if (!inc.empty()) {
            add(buildDir / inc);
        }
    }
    return out;
}

/// Путь к собранному архиву (`-o libX.a/.so`), если манифест должен ссылаться на него.
std::optional<fs::path> manifestArchive(const BuildRequest& spec) {
    if (spec.outputFile.empty()) {
        return std::nullopt;
    }
    const std::string ext = spec.outputFile.extension().string();
    if (ext != ".a" && ext != ".so" && ext != ".dylib") {
        return std::nullopt;
    }
    return fs::absolute(spec.outputFile).lexically_normal();
}

/// Имя библиотеки для `-l` из имени файла архива (`libb.a` → `b`).
std::string archiveLinkName(const fs::path& archive) {
    std::string stem = archive.stem().string();
    if (stem.rfind("lib", 0) == 0 && stem.size() > 3) {
        stem.erase(0, 3);
    }
    return stem;
}

bool manifestNeedsPthread(const BuildRequest& spec, const BuildInputs& inputs) {
    return !inputs.stdlibDir.empty() || hasHeader(spec.runtimeHeaders, "trust/stack_check.hpp");
}

std::vector<std::string> manifestLinkOptions(const BuildRequest& spec, const BuildInputs& inputs) {
    std::vector<std::string> options = inputs.linkPlan.linkOptions;
    if (manifestNeedsPthread(spec, inputs) && std::find(options.begin(), options.end(), "-pthread") == options.end()) {
        options.push_back("-pthread");
    }
    return options;
}

} // namespace

std::string composePkgConfig(std::string_view name, const BuildRequest& spec, const BuildInputs& inputs) {
    const fs::path buildDir = fs::absolute(spec.cpptPath.parent_path()).lexically_normal();
    const std::optional<fs::path> archive = manifestArchive(spec);
    std::string pc;
    pc += "prefix=" + buildDir.generic_string() + "\n";
    pc += "Name: " + std::string(name) + "\n";
    pc += "Description: Generated by TrustLang\n";
    pc += "Version: " + std::string(TRUST_VERSION) + "\n";
    pc += "Libs:";
    if (archive.has_value()) {
        pc += " -L" + archive->parent_path().generic_string() + " -l" + archiveLinkName(*archive);
    }
    for (const std::string& lib : externalLinkLibs(spec, inputs)) {
        pc += " " + lib;
    }
    for (const std::string& opt : manifestLinkOptions(spec, inputs)) {
        pc += " " + opt;
    }
    pc += "\n";
    pc += "Cflags:";
    // Целевой стандарт C++ — потребитель обязан собираться под него ([target.facts-owner]/[target.executability]): рантайм-заголовки
    // TrustLang невыразимы ниже (`BuildRequest::cppStandard` из целевого контракта).
    if (!spec.cppStandard.empty()) {
        pc += " -std=" + spec.cppStandard;
    }
    for (const std::string& inc : manifestIncludeDirs(spec, inputs)) {
        pc += " -I" + inc;
    }
    pc += "\n";
    return pc;
}

std::string composeCmakeExport(std::string_view name, const BuildRequest& spec, const BuildInputs& inputs) {
    const std::optional<fs::path> archive = manifestArchive(spec);
    const std::string n(name);
    std::string cm;
    cm += "cmake_minimum_required(VERSION 3.16)\n";
    if (archive.has_value()) {
        const std::string ext = archive->extension().string();
        const bool shared = ext == ".so" || ext == ".dylib";
        cm += "add_library(" + n + (shared ? " SHARED IMPORTED)\n" : " STATIC IMPORTED)\n");
        cm += "set_target_properties(" + n + " PROPERTIES IMPORTED_LOCATION \"" + archive->generic_string() + "\")\n";
        if (!shared) {
            cm += "set_target_properties(" + n + " PROPERTIES IMPORTED_LINK_INTERFACE_LANGUAGES \"CXX\")\n";
        }
    } else {
        cm += "add_library(" + n + " INTERFACE)\n";
    }
    cm += "target_include_directories(" + n + " INTERFACE ${CMAKE_CURRENT_LIST_DIR}";
    for (const std::string& inc : manifestIncludeDirs(spec, inputs)) {
        cm += " \"" + inc + "\"";
    }
    cm += ")\n";
    // Требование целевого стандарта C++ (c++NN -> cxx_std_NN): рантайм-заголовки TrustLang
    // невыразимы ниже ([target.facts-owner]/[target.executability]). Пустое значение стандарта -> строка не эмитится.
    if (spec.cppStandard.rfind("c++", 0) == 0) {
        cm += "target_compile_features(" + n + " INTERFACE cxx_std_" + spec.cppStandard.substr(3) + ")\n";
    }
    const bool needsPthread = manifestNeedsPthread(spec, inputs);
    if (needsPthread) {
        cm += "find_package(Threads REQUIRED)\n";
    }
    cm += "target_link_libraries(" + n + " INTERFACE";
    for (const std::string& lib : externalLinkLibs(spec, inputs)) {
        cm += " " + lib;
    }
    for (const std::string& opt : inputs.linkPlan.linkOptions) {
        cm += " " + opt;
    }
    if (needsPthread && std::find(inputs.linkPlan.linkOptions.begin(), inputs.linkPlan.linkOptions.end(), "-pthread") == inputs.linkPlan.linkOptions.end()) {
        cm += " Threads::Threads";
    }
    cm += ")\n";
    return cm;
}

std::string composeMesonExport(std::string_view name, const BuildRequest& spec, const BuildInputs& inputs) {
    const std::string n(name);
    const std::optional<fs::path> archive = manifestArchive(spec);
    std::string ms;
    // Требование целевого стандарта C++ ([target.facts-owner]/[target.executability]): рантайм-заголовки TrustLang невыразимы ниже.
    if (!spec.cppStandard.empty()) {
        ms += "project('" + n + "', 'cpp', default_options: ['cpp_std=" + spec.cppStandard + "'])\n";
    } else {
        ms += "project('" + n + "', 'cpp')\n";
    }
    ms += n + "_inc = include_directories('.'";
    for (const std::string& inc : manifestIncludeDirs(spec, inputs)) {
        ms += ", '" + inc + "'";
    }
    ms += ")\n";
    ms += n + "_dep = declare_dependency(\n  include_directories: " + n + "_inc,\n  link_args: [";
    bool first = true;
    if (archive.has_value()) {
        ms += "'" + archive->generic_string() + "'";
        first = false;
    }
    for (const std::string& lib : externalLinkLibs(spec, inputs)) {
        ms += (first ? "" : ", ") + std::string("'") + lib + "'";
        first = false;
    }
    for (const std::string& opt : manifestLinkOptions(spec, inputs)) {
        ms += (first ? "" : ", ") + std::string("'") + opt + "'";
        first = false;
    }
    ms += "])\n";
    return ms;
}

bool writeBuildFiles(const BuildRequest& spec, BuildInputs& inputs) {
    std::string prepareError;
    if (!prepareBuildInputs(spec, inputs, prepareError)) {
        trust::errs() << "error: " << prepareError << "\n";
        return false;
    }
    const fs::path buildDir = spec.cpptPath.parent_path();
    const fs::path basename = spec.cpptPath.stem();
    const bool usesStackCheck = hasHeader(spec.runtimeHeaders, "trust/stack_check.hpp");
    const bool usesSync = hasHeader(spec.runtimeHeaders, "trust/trusted-cpp-sync.hpp");
    // Entry-обёртка читает только sync-deadlock дефолт из опций драйвера.
    PipelineOpts entryOpts;
    entryOpts.sync_deadlock_timeout = spec.syncDeadlockTimeout;

    // Entry-файл только у многофайлового исполняемого режима: в single-file обёртка main
    // уже встроена в главный `.cppt` транспилятором (SRC_MAIN не заполняется).
    if (spec.compileMode == CompileMode::Executable && !spec.singleFile) {
        const fs::path mainPath = buildDir / (basename.string() + "_main" + std::string(kTranslationUnitExtension));
        std::ofstream mainOfs(mainPath);
        if (!mainOfs) {
            trust::errs() << "error: failed to create entry file: " << mainPath << "\n";
            return false;
        }
        mainOfs << "// This file was generated automatically by TrustLang " TRUST_VERSION " on " << utils::currentDate() << "\n"
                << "// Generated entry point by trust pipeline\n"
                << "// Module: " << spec.cpptPath.filename().string() << "\n\n";
        mainOfs << buildEntryMainSource(entryOpts, usesStackCheck, usesSync, spec.entryFunctionName, spec.entryParams);
        if (!mainOfs) {
            trust::errs() << "error: failed to write entry file: " << mainPath << "\n";
            return false;
        }
        inputs.mainCpptPath = mainPath;
        if (spec.verbose) {
            trust::errs() << "info: generated entry file: " << mainPath << "\n";
        }
    }

    {
        std::ofstream makefile(buildDir / "Makefile");
        if (!makefile) {
            trust::errs() << "error: failed to create Makefile in " << buildDir << "\n";
            return false;
        }
        makefile << "# Generated by trust pipeline - do not edit manually\n";
        makefile << "# To rebuild: make -C " << buildDir << "\n\n";
        makefile << trust::build::kMakefileBuild;
    }

    const std::string conf = composeBuildConf(spec, inputs, inputs.mainCpptPath);
    {
        std::ofstream confFile(buildDir / "build.conf");
        if (!confFile) {
            trust::errs() << "error: failed to create build.conf in " << buildDir << "\n";
            return false;
        }
        confFile << conf;
    }

    {
        // Лицензия: build-каталог самодостаточен (архив --emit-build-dir не включает дерево проекта).
        std::ofstream license(buildDir / "LICENSE", std::ios::binary);
        if (!license) {
            trust::errs() << "error: failed to create LICENSE in " << buildDir << "\n";
            return false;
        }
        license.write(kEmbeddedLicense, static_cast<std::streamsize>(sizeof(kEmbeddedLicense) - 1));
        if (!license) {
            trust::errs() << "error: failed to write LICENSE in " << buildDir << "\n";
            return false;
        }
    }
    return true;
}

} // namespace trust::toolchain