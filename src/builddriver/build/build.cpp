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
#include "builddriver/build/cpp_diagnostics.hpp"
#include "diag/severity.hpp"
#include "sourcemap/mapper.hpp"
#include "trust/llvm_runtime.h"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#ifndef _WIN32
#include <sys/wait.h>
#endif

namespace trust {

namespace {

namespace fs = std::filesystem;

/// Формат структурированных диагностик C++-компилятора, выбранный для пробы поддержки.
enum class CppDiagnosticFormat { Raw, GccJson, ClangSarif };

/// Дополнить строку опций компилятора ещё одной (с пробелом-разделителем, без leading-пробела).
std::string appendCompilerOption(const std::string& base, std::string_view option) {
    return base.empty() ? std::string(option) : base + " " + std::string(option);
}

/// Пересчёт 1-based столбца в кодовых точках UTF-8 (clang SARIF) в 1-based байтовый столбец.
/// Пустая строка — исходное значение.
std::uint32_t codepointColumnToByte(std::string_view line, std::uint32_t codepointColumn) {
    if (codepointColumn <= 1) {
        return 1;
    }
    std::uint32_t bytes = 0;
    std::uint32_t codePoint = 1;
    for (std::size_t i = 0; i < line.size() && codePoint < codepointColumn; ++i) {
        ++bytes;
        if ((static_cast<unsigned char>(line[i]) & 0xC0) != 0x80) {
            ++codePoint;
        }
    }
    return bytes + 1;
}

/// Путь исполняемого файла при `--run`: `-o`, иначе `<build_dir>/<stem>`.
fs::path runExecutablePath(const PipelineOpts& opts, const fs::path& cpptPath) {
    if (!opts.output_file.empty()) {
        return fs::path(opts.output_file);
    }
    return cpptPath.parent_path() / cpptPath.stem();
}

/// Оболочковое экранирование одного аргумента командной строки (одинарные кавычки).
std::string shellQuoteArg(const std::string& value) {
    std::string quoted = "'";
    for (const char c : value) {
        if (c == '\'') {
            quoted += "'\\''";
        } else {
            quoted += c;
        }
    }
    quoted += "'";
    return quoted;
}

int runExecutable(const fs::path& exe, const std::vector<std::string>& args) {
    toolchain::prepareRunEnvironment();
    std::string command = shellQuoteArg(exe.string());
    for (const std::string& arg : args) {
        command += " " + shellQuoteArg(arg);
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

/// P-08: копирует публичные заголовки модуля (модульные `<enc>.hppt`, включая сгенерированные
/// builtin) и runtime-заголовки `trust/*.hpp` в `<dir>`, чтобы C++-потребитель собрался одним
/// `-I<dir>` без знания приватного `.trust/<stem>/builtin` layout'а и без `-I` в stdlib/include.
bool emitPublicHeaders(const PipelineOpts& opts, const Pipeline::ModuleOutputs& modules) {
    namespace fs = std::filesystem;
    const fs::path pub(opts.emit_public_header_dir);
    std::error_code ec;
    fs::create_directories(pub, ec);
    if (ec) {
        trust::errs() << "error: cannot create public header dir '" << pub.string() << "': " << ec.message() << "\n";
        return false;
    }
    for (const fs::path& header : modules.headerPaths) {
        std::error_code c;
        fs::copy_file(header, pub / header.filename(), fs::copy_options::overwrite_existing, c);
        if (c) {
            trust::errs() << "error: cannot copy public header '" << header.string() << "': " << c.message() << "\n";
            return false;
        }
    }
    // Сгенерированные заголовки тянут и `trust/*.hpp`, и `stdlib/*.hpp` (напр. stdlib/async/generator.hpp):
    // копируем СОДЕРЖИМОЕ каталога материализованного stdlib-include в pub, сохраняя подкаталоги
    // (`trust/`, `stdlib/`), чтобы они резолвились одним `-I<pub>`.
    const fs::path stdlibInclude = computeBuildDir(opts) / "stdlib" / "include";
    if (fs::is_directory(stdlibInclude, ec)) {
        for (const fs::directory_entry& entry : fs::directory_iterator(stdlibInclude, ec)) {
            fs::copy(entry.path(), pub / entry.path().filename(), fs::copy_options::recursive | fs::copy_options::overwrite_existing, ec);
            if (ec) {
                trust::errs() << "error: cannot copy runtime headers: " << ec.message() << "\n";
                return false;
            }
        }
    }
    return true;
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

/// Признак того, что ошибка относится к инстанцированию шаблона (цепочка «instantiation»),
/// включая вложенные note-кадры.
bool mentionsInstantiation(const CppDiagnostic& diag) {
    if (diag.message.find("instantiation") != std::string::npos) {
        return true;
    }
    for (const CppDiagnostic& child : diag.children) {
        if (mentionsInstantiation(child)) {
            return true;
        }
    }
    return false;
}

/// Напечатать переданный текст как есть (сырой вывод компилятора/линкера без парсинга).
void printRawOutput(const std::string& text) {
    if (text.empty()) {
        return;
    }
    trust::errs() << text;
    if (text.back() != '\n') {
        trust::errs() << '\n';
    }
}

/// Маппинг JSON-диагностик C++-компилятора на `.src` (P3-3): позиция в сгенерированном `.cppt`
/// переводится в позицию TrustLang-исходника через `sourcemap` (владелец cpp↔src). Вывод
/// компилятора запрашивается в JSON; НЕ-JSON вывод (ошибки линковки, шум make) печатается сырым
/// текстом без парсинга.
void printUnmappedDiagnostic(const CppDiagnostic& diag, int depth = 0) {
    const std::string indent(static_cast<std::size_t>(depth) * 2, ' ');
    if (!diag.file.empty()) {
        trust::errs() << indent << diag.file << ":" << diag.line << ":" << diag.column << ": ";
    } else {
        trust::errs() << indent;
    }
    trust::errs() << severityName(diag.severity) << ": " << diag.message << "\\n";
    for (const CppDiagnostic& child : diag.children) {
        printUnmappedDiagnostic(child, depth + 1);
    }
}

void reportMappedCppDiagnostics(const fs::path& cpptPath, const std::string& compilerOutput, CppDiagnosticFormat format, bool quiet = false) {
    std::vector<CppDiagnostic> diagnostics;
    if (format == CppDiagnosticFormat::GccJson) {
        diagnostics = parseCppDiagnosticsJson(compilerOutput);
    } else if (format == CppDiagnosticFormat::ClangSarif) {
        diagnostics = parseCppDiagnosticsSarif(compilerOutput);
    }
    if (diagnostics.empty()) {
        printRawOutput(compilerOutput);
        return;
    }
    fs::path mapPath = cpptPath;
    mapPath.replace_extension(".mapt");
    std::error_code ec;
    std::unique_ptr<SourceMapReader> reader;
    if (fs::exists(mapPath, ec)) {
        std::ifstream mapFile(mapPath, std::ios::binary);
        if (mapFile) {
            const std::vector<unsigned char> bytes{std::istreambuf_iterator<char>(mapFile), std::istreambuf_iterator<char>()};
            reader = SourceMapReader::fromMsgpack(bytes.data(), bytes.size());
        }
    }
    if (reader) {
        // Карта хранит только имена и маппинги: тексты файлов нужны для пересчёта строк/колонок
        // (`calc_line_offset`/`calc_column`). Имена в карте относительны РАЗНЫХ баз: `.cppt` —
        // каталога сборки, `.src` — рабочего каталога процесса; грузим двумя проходами (неудача
        // одного прохода не затирает уже загруженный текст — см. readSingleFile).
        reader->readFilesFromDisk(cpptPath.parent_path().string());
        reader->readFilesFromDisk(fs::current_path().string());
    }
    const std::string cpptName = cpptPath.filename().string();
    const ReaderFile cppIdx = reader ? reader->findFileIdxByBasename(cpptName) : ReaderFile{};
    bool templateHint = false;
    bool printedAny = false;
    for (const CppDiagnostic& diag : diagnostics) {
        templateHint = templateHint || mentionsInstantiation(diag);
        if (quiet && diag.severity == Severity::Warning) {
            continue; // -q подавляет предупреждения, но НИКОГДА не ошибки
        }
        const bool canMap = reader && !cppIdx.isInvalid() && fs::path(diag.file).filename().string() == cpptName;
        if (canMap) {
            const SourceMapReader::Location lineStart = reader->locFromLine(cppIdx, diag.line);
            if (!lineStart.isInvalid()) {
                std::uint32_t column = diag.column;
                if (diag.column_in_code_points && column > 0) {
                    column = codepointColumnToByte(reader->sourceLine(cppIdx, diag.line), column);
                }
                const std::uint32_t offset = lineStart.offset() + (column > 0 ? column - 1 : 0);
                const SourceMapReader::Location cppLoc = reader->makeLoc(cppIdx, offset);
                const std::optional<SourceMapReader::MappingHit> hit = reader->mappingAt(cppLoc);
                if (hit.has_value()) {
                    const SourceMapReader::Location srcBegin = hit->range.begin;
                    const std::string_view srcFile = reader->filename(srcBegin.fileIdx());
                    const FileEntry::LineColumn srcPos = reader->lineColumn(srcBegin);
                    trust::errs() << severityName(diag.severity) << ": " << srcFile << ":" << srcPos.line << ":" << srcPos.column << ": " << diag.message
                                  << "\n";
                    for (const CppDiagnostic& child : diag.children) {
                        printUnmappedDiagnostic(child, 1);
                    }
                    printedAny = true;
                    continue;
                }
            }
        }
        // Немаппящаяся диагностика (заголовок `.hppt`, шаблон, линковка, сгенерированный код) не теряется.
        printUnmappedDiagnostic(diag);
        printedAny = true;
    }
    if (!printedAny && !compilerOutput.empty()) {
        printRawOutput(compilerOutput);
    }
    if (templateHint) {
        trust::errs() << "note: the error is inside a template instantiation; consider strengthening the template's "
                         "type constraints in the .src (bounds `<T:Base>` or a static_assert)\n";
    }
}

} // namespace

/// LLVM-backend path: pipeline emits `<stem>.o`, then the build layer links it with the
/// C++-ABI runtime archive into an executable (EmitObject -> CollectLinkInputs -> Link).
int compileLlvmProgram(Pipeline& pipeline, const PipelineOpts& opts, MapperFile inputFile) {
    if (opts.compile_mode != CompileMode::Executable) {
        trust::errs() << "error: LLVM backend supports only executable output\n";
        return 1;
    }
    if (opts.runtime_link == RuntimeLink::Shared) {
        trust::errs() << "error: LLVM backend supports static runtime linking only\n";
        return 1;
    }
    if (opts.print_link_flags || opts.emit_build_dir_only || !opts.emit_build_manifest.empty() || !opts.emit_public_header_dir.empty()) {
        trust::errs() << "error: selected build option is not supported with --backend=llvm\n";
        return 1;
    }
    if (!opts.link_libs_cli.empty() || !opts.link_dirs.empty()) {
        trust::errs() << "error: --link/-L are not supported with --backend=llvm\n";
        return 1;
    }
    if (!opts.compiler_options.empty()) {
        trust::errs() << "error: --options is not supported with --backend=llvm\n";
        return 1;
    }
    std::optional<PipelineResult> out = pipeline.runLlvmToFile(inputFile);
    if (!out || !out->artifacts.llvm || out->artifacts.llvm->objectPath.empty()) {
        return 1;
    }
    const fs::path objectPath = out->artifacts.llvm->objectPath;
    const fs::path exe = opts.output_file.empty() ? (objectPath.parent_path() / fs::path(opts.input_file).stem()) : fs::path(opts.output_file);
    const std::string runtimeArchive = TRUST_DEFAULT_LLVM_RUNTIME_ARCHIVE;
    const std::string command = shellQuoteArg(TRUST_DEFAULT_LLVM_LINKER) + " -o " + shellQuoteArg(exe.string()) + " " + shellQuoteArg(objectPath.string()) +
                                " " + shellQuoteArg(runtimeArchive);
    if (opts.verbose) {
        trust::errs() << "info: running: " << command << "\n";
    }
    const int status = std::system(command.c_str());
#ifndef _WIN32
    if (status == -1 || !WIFEXITED(status) || WEXITSTATUS(status) != 0) {
#else
    if (status != 0) {
#endif
        trust::errs() << "error: LLVM link failed\n";
        return 1;
    }
    if (opts.run) {
        return runExecutable(exe, opts.run_args);
    }
    return 0;
}

int compileProgram(Pipeline& pipeline, const PipelineOpts& opts, MapperFile inputFile) {
    if (backend::parseBackendId(opts.backend) == backend::BackendId::Llvm) {
        return compileLlvmProgram(pipeline, opts, inputFile);
    }
    if (auto cached = tryRunCached(opts)) {
        return *cached;
    }
    // I-02/P-09: реальная сборка без компилятора запрещена — иначе make стартует по заведомо
    // отсутствующему пути и падает невнятно. Кеш-путь выше и эмиссия build-каталога/флагов
    // линковки компилятора не требуют.
    if (opts.compiler.empty() && !opts.emit_build_dir_only && !opts.print_link_flags) {
        trust::errs() << "error: no C++ compiler found; set CXX or pass --compiler <path>\n";
        return 1;
    }
    std::optional<PipelineResult> out = pipeline.runCppToFile(inputFile);
    if (!out || !out->artifacts.cpp) {
        return 1;
    }
    EXPECT(out->semantics.has_value() && "C++ run must carry the semantic model for module units");
    Pipeline::ModuleOutputs modules = pipeline.generateModuleOutputs(
        out->mainModuleIndex, *out->semantics, out->representations ? &*out->representations : nullptr, out->hirNodes ? &*out->hirNodes : nullptr);
    if (!modules.ok) {
        return 1;
    }

    toolchain::BuildRequest spec;
    spec.cpptPath = out->artifacts.cpp->path;
    spec.moduleCpptPaths = modules.cpptPaths;
    // Рантайм-заголовки и @[link@]-библиотеки главного файла + модулей — только реально использованные.
    spec.runtimeHeaders = out->artifacts.cpp->deps.packageHeaders;
    spec.runtimeHeaders.insert(spec.runtimeHeaders.end(), modules.deps.packageHeaders.begin(), modules.deps.packageHeaders.end());
    spec.linkLibs = out->artifacts.cpp->deps.linkLibs;
    spec.linkLibs.insert(spec.linkLibs.end(), modules.deps.linkLibs.begin(), modules.deps.linkLibs.end());
    // `-l<lib>` из CLI — тот же канал линковки, что и `@[link(...)@]` (единый список spec.linkLibs).
    spec.linkLibs.insert(spec.linkLibs.end(), opts.link_libs_cli.begin(), opts.link_libs_cli.end());
    // Entry-имя — единственная формула `moduleEntryIdent(logical)` (владелец — `location`).
    spec.entryFunctionName = moduleEntryIdent(pipeline.moduleLogicalName(out->mainModuleIndex));
    spec.entryParams = out->artifacts.cpp->entryParams;
    // Стандарт целевого C++ — из контракта прогона (единственный источник значения, [target.facts-owner]).
    spec.cppStandard = pipeline.targetContract().targetInfo().cpp_standard;
    // Целевое устройство — из того же контракта ([target.facts-owner]); отражается в generated C++ build.conf.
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
    std::string compilerOutput;
    // Потоковая компиляция: диагностики запрашиваются в структурированном формате (GCC — JSON,
    // clang — SARIF). Компилятор без обоих форматов — вывод печатается сырым текстом без парсинга.
    CppDiagnosticFormat diagFormat = CppDiagnosticFormat::Raw;
    if (!spec.compiler.empty()) {
        if (toolchain::compilerSupportsJsonDiagnostics(spec.compiler)) {
            diagFormat = CppDiagnosticFormat::GccJson;
        } else if (toolchain::compilerSupportsSarifDiagnostics(spec.compiler)) {
            diagFormat = CppDiagnosticFormat::ClangSarif;
        }
    }
    toolchain::BuildRequest linkSpec = spec;
    if (diagFormat == CppDiagnosticFormat::GccJson) {
        linkSpec.compilerOptions = appendCompilerOption(spec.compilerOptions, "-fdiagnostics-format=json");
    } else if (diagFormat == CppDiagnosticFormat::ClangSarif) {
        linkSpec.compilerOptions = appendCompilerOption(appendCompilerOption(spec.compilerOptions, "-fdiagnostics-format=sarif"), "-Wno-sarif-format-unstable");
    }
    if (!toolchain::compileAndLink(linkSpec, &compilerOutput, /*printRawOutput=*/diagFormat == CppDiagnosticFormat::Raw)) {
        reportMappedCppDiagnostics(spec.cpptPath, compilerOutput, diagFormat, opts.quiet);
        return 1;
    }
    // P-08: публичные заголовки для C++-потребителя. Сборка материализовала stdlib-include,
    // поэтому каталог `trust/`+`stdlib/` уже доступен для копирования.
    if (!opts.emit_public_header_dir.empty() && !emitPublicHeaders(opts, modules)) {
        return 1;
    }
    if (opts.run && opts.compile_mode == CompileMode::Executable) {
        return runExecutable(runExecutablePath(opts, spec.cpptPath), opts.run_args);
    }
    return 0;
}

} // namespace trust