#include "pipeline/cli.hpp"
#include "driver/cli.hpp"
#include "trust/default_compiler.h"
#include "diag/diag_formatter.hpp"
#include "diag/diag_set.hpp"
#include "driver/project_config.hpp"
#include "semantic/solver.hpp"
#include "semantic/analysis_api.hpp"
#include "trust/version.h"
#include "utils/utils.hpp"
#include "pipeline/backend/backend_plugin.hpp"
#include "target/triple.hpp"
#include "target/cpp_standard.hpp"

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace trust {

namespace {

namespace fs = std::filesystem;

// Проверка исполняемости файла — единая реализация utils::isExecutableFile (без локального дубля).
using utils::isExecutableFile;

// Поиск имени в $PATH (первое исполняемое вхождение). Пустой путь — не найдено.
fs::path findInPath(std::string_view name) {
    const char* pathEnv = std::getenv("PATH");
    if (!pathEnv) {
        return {};
    }
    std::string_view paths(pathEnv);
    while (true) {
        const auto colon = paths.find(':');
        const std::string_view entry = paths.substr(0, colon);
        if (!entry.empty()) {
            fs::path cand = fs::path(std::string(entry)) / std::string(name);
            if (isExecutableFile(cand)) {
                return cand;
            }
        }
        if (colon == std::string_view::npos) {
            break;
        }
        paths = paths.substr(colon + 1);
    }
    return {};
}

// Версионированные имена `base-N` в $PATH в порядке убывания N (свежее — раньше).
fs::path findVersioned(std::string_view base) {
    for (int n = 30; n >= 10; --n) {
        const fs::path p = findInPath(std::string(base) + "-" + std::to_string(n));
        if (!p.empty()) {
            return p;
        }
    }
    return {};
}

// Автовыбор C++-компилятора (I-02/P-09 из trustlang-feedback). Приоритет: `--compiler` уже
// в opts.compiler и до сюда не доходит; здесь — $CXX, $TRUST_CXX, PATH (`c++`/`g++`/`clang++`),
// версионированные `clang++-N`/`g++-N`; запечённый `TRUST_DEFAULT_COMPILER` — только если реально
// исполняем (иначе жёсткое имя версии ломает перенос между дистрибутивами). Пустой результат —
// builddriver при реальной сборке даст `no C++ compiler found` (без запуска make по битому пути).
std::string resolveCppCompiler() {
    if (const char* cxx = std::getenv("CXX"); cxx && *cxx) {
        fs::path p(cxx);
        if (isExecutableFile(p) || !findInPath(cxx).empty()) {
            return cxx;
        }
    }
    if (const char* tc = std::getenv("TRUST_CXX"); tc && *tc) {
        if (isExecutableFile(fs::path(tc)) || !findInPath(tc).empty()) {
            return tc;
        }
    }
    // Запечённый при сборке toolchain компилятор совместим с его флагами (clang-специфичные,
    // напр. `-fstack-size-section`) → предпочитаем его, если он есть на машине; иначе (типовой
    // случай переноса — битое имя версии) — поиск по PATH ($clang++/g++/c++) и версиям.
    const fs::path baked(TRUST_DEFAULT_COMPILER);
    if (isExecutableFile(baked)) {
        return baked.string();
    }
    for (std::string_view name : {"clang++", "g++", "c++"}) {
        const fs::path p = findInPath(name);
        if (!p.empty()) {
            return p.string();
        }
    }
    for (std::string_view base : {"clang++", "g++"}) {
        const fs::path p = findVersioned(base);
        if (!p.empty()) {
            return p.string();
        }
    }
    return {};
}

/// Запись единой таблицы error-кодов (проекция реестра; не второе хранилище).
struct ErrorCodeEntry {
    std::uint32_t code;
    std::string_view component;
    std::string_view message;
};

void printErrorCodeTable() {
    std::vector<ErrorCodeEntry> entries;
    forEachErrorTable([&](std::string_view component, ErrorTable table) {
        for (const ErrorDesc& d : table) {
            entries.push_back(ErrorCodeEntry{d.code, component, d.message});
        }
    });
    std::sort(entries.begin(), entries.end(), [](const ErrorCodeEntry& a, const ErrorCodeEntry& b) { return a.code < b.code; });
    std::string out = "TrustLang " + std::string(TRUST_VERSION) + " error codes (" + std::to_string(entries.size()) + ")\n";
    for (const ErrorCodeEntry& e : entries) {
        out += std::to_string(e.code) + "  " + std::string(e.component) + "  " + std::string(e.message) + "\n";
    }
    outs() << out;
}

bool printErrorExplain(std::string_view text) {
    std::uint32_t code = 0;
    const auto [ptr, ec] = std::from_chars(text.data(), text.data() + text.size(), code);
    if (ec != std::errc{} || ptr != text.data() + text.size()) {
        return false;
    }
    bool found = false;
    forEachErrorTable([&](std::string_view component, ErrorTable table) {
        if (found) {
            return;
        }
        for (const ErrorDesc& d : table) {
            if (d.code == code) {
                outs() << "error[" << d.code << "] (" << component << "): " << d.message << "\n";
                found = true;
                return;
            }
        }
    });
    return found;
}

} // namespace

ParseResult parseCommandLine(std::span<char*> argv) {
    ParseResult result;

    if (argv.empty()) {
        return result;
    }

    // Компилятор по умолчанию НЕ запекается здесь: если пользователь не задал `--compiler`,
    // он разрешается автовыбором (resolveCppCompiler) в конце разбора (I-02/P-09).

    // Арity-aware табличный парсер опций драйвера (см. cli.hpp): сам собирает -W в
    // diag_args, позиционные отдельно (не «доедаются» опциями-списками), ошибки -> errs().
    std::vector<std::string> args;
    args.reserve(argv.size());
    for (std::size_t i = 0; i < argv.size(); ++i) {
        args.emplace_back(argv[i]);
    }
    const std::string err = parseDriverArgs(result, args);
    if (!err.empty()) {
        trust::errs() << "error: " << err << "\n";
        result.exit_code = 1;
    }
    if (result.exit_code != 0) {
        return result;
    }

    // `-Whelp`: справка по диагностикам (печатается в trustc.cpp, нужен Context). Здесь
    // только определяем, что входной файл не требуется. Единый флаг справки -
    // Options::helpRequested() (set в parseArgv через applyDiagnostics); раннее значение
    // для пропуска проверки входного файла - ParseResult::diag_help_requested (из парсера).
    const bool diag_help = result.diag_help_requested;

    // --help / --version
    if (result.opts.help_requested) {
        trust::outs() << driverHelp();
        return result;
    }
    if (result.opts.version_requested) {
        // Брендовое имя проекта (TrustLang), как у Python/rustc - версия печатается
        // с заглавным именем. Это же имя - единственный уникальный идентификатор,
        // по которому shell-completion отличает наш компилятор от другого бинаря.
        trust::outs() << "TrustLang " << TRUST_VERSION << "\n";
        return result;
    }

    // Справка по error-кодам (единый реестр) — выход без входного файла.
    if (result.opts.print_error_codes) {
        printErrorCodeTable();
        return result;
    }
    if (!result.opts.explain_code.empty()) {
        if (!printErrorExplain(result.opts.explain_code)) {
            trust::errs() << "error: unknown error code '" << result.opts.explain_code << "'\n";
            result.exit_code = 1;
        }
        return result;
    }

    // `-Whelp`: справка по диагностикам применяется в trustc.cpp (нужен Context/Options);
    // здесь только пропускаем проверку входного файла.
    if (diag_help) {
        return result;
    }

    // --format-dump-config / --complete-options / --complete-files: входной файл не требуется.
    if (result.opts.format_dump_config || result.opts.complete_options || result.opts.complete_files) {
        return result;
    }

    // Проверка входного файла
    if (result.opts.input_file.empty()) {
        trust::errs() << "error: no input file specified\n";
        trust::errs() << driverHelp();
        result.exit_code = 1;
        return result;
    }

    // Валидация взаимоисключающих флагов dsl
    if (result.opts.no_dsl && !result.opts.dsl_file.empty()) {
        trust::errs() << "error: --dsl and --no-dsl are mutually exclusive\n";
        result.exit_code = 1;
        return result;
    }

    // Валидация значения --keyword-sigil (обработка '@' у ключевых слов в форматтере).
    if (!result.opts.keyword_sigil.empty()) {
        trust::config::KeywordSigil ks;
        if (!trust::config::keywordSigilFromString(result.opts.keyword_sigil, ks)) {
            trust::errs() << "error: invalid value for --keyword-sigil: '" << result.opts.keyword_sigil << "' (expected: remove|add|none)\n";
            result.exit_code = 1;
            return result;
        }
    }

    // Валидация значения --diagnostics-format (машиночитаемый формат диагностик).
    if (!result.opts.diagnostics_format.empty() && !trust::diagnosticsFormatFromName(result.opts.diagnostics_format)) {
        trust::errs() << "error: invalid value for --diagnostics-format: '" << result.opts.diagnostics_format << "' (expected: text|json|sarif)\n";
        result.exit_code = 1;
        return result;
    }

    // Валидация значения --solver-mode (см. include/semantic/solver.hpp): только поведенческие режимы.
    if (!result.opts.solver_mode.empty() && !analysis::parseSolverMode(result.opts.solver_mode)) {
        trust::errs() << "error: invalid value for --solver-mode: '" << result.opts.solver_mode << "' (expected: assert|export|calculate)\n";
        result.exit_code = 1;
        return result;
    }

    // Валидация значения --stack-check (режим контроля переполнения стека).
    if (!result.opts.stack_check_mode.empty() && !analysis::parseStackCheckMode(result.opts.stack_check_mode)) {
        trust::errs() << "error: invalid value for --stack-check: '" << result.opts.stack_check_mode << "' (expected: off|explicit|recursion|auto)\n";
        result.exit_code = 1;
        return result;
    }

    // Валидация значения --target-device (целевое устройство сгенерированного кода).
    if (!result.opts.target_device.empty() && result.opts.target_device != "cpu" && result.opts.target_device != "gpu") {
        trust::errs() << "error: invalid value for --target-device: '" << result.opts.target_device << "' (expected: cpu|gpu)\n";
        result.exit_code = 1;
        return result;
    }

    // Валидация значения --backend (выбор бэкенда кодогенерации): строковый CLI-вход разбирается
    // единым кодеком в BackendId ([fact.canonicalizer]/[antipatterns.forbidden]); выбираемым может быть только кодогенератор.
    const auto selected_backend = trust::backend::parseBackendId(result.opts.backend);
    if (!selected_backend.has_value() || !trust::backend::isSelectableBackend(*selected_backend)) {
        trust::errs() << "error: invalid value for --backend: '" << result.opts.backend << "' (expected: " << trust::backend::selectableBackendLabels()
                      << ")\n";
        result.exit_code = 1;
        return result;
    }

    // Backends are runtime plugins (libtrust-<label>.so): a required-but-absent backend is rejected
    // fail-closed (AGENTS §5), not silently. Single source of the message (F7).
    const auto requireBackend = [&result](trust::backend::BackendId id) -> bool {
        const auto& registry = trust::backend::backendRegistry();
        if (registry.available(id)) {
            return true;
        }
        registry.reportUnavailable(id);
        result.exit_code = 1;
        return false;
    };
    if (*selected_backend == trust::backend::BackendId::Llvm && !requireBackend(trust::backend::BackendId::Llvm)) {
        return result;
    }
    if (hasEmitFlag(result.opts.emit_flags, EmitFlags::Llvm) && !requireBackend(trust::backend::BackendId::Llvm)) {
        return result;
    }

    // `--solver-mode=assert` is a semantic transform (no plugin); `export`/`calculate` and `--verify`
    // run the SMT backend - reject fail-closed when the plugin is not loaded.
    if (!result.opts.solver_mode.empty()) {
        const auto smode = analysis::parseSolverMode(result.opts.solver_mode);
        const bool needs_smt = smode.has_value() && (*smode == analysis::SolverMode::kExport || *smode == analysis::SolverMode::kCalculate);
        if (needs_smt && !requireBackend(trust::backend::BackendId::Smt)) {
            return result;
        }
    }
    if (!result.opts.verify.empty() && !requireBackend(trust::backend::BackendId::Smt)) {
        return result;
    }

    // Валидация --target: triple должен классифицироваться в поддерживаемую OS (нет тихого fallback).
    if (!result.opts.target_triple.empty() && trust::parseTriple(result.opts.target_triple).osKind == trust::TargetOs::Unknown) {
        trust::errs() << "error: unsupported --target triple '" << result.opts.target_triple << "' (expected windows|linux|darwin)\n";
        result.exit_code = 1;
        return result;
    }

    // Валидация --cpp-standard: написания нет в таблице уровней -> ошибка (нет тихого fallback).
    if (!result.opts.cpp_standard.empty() && !trust::parseCppStandard(result.opts.cpp_standard)) {
        trust::errs() << "error: invalid value for --cpp-standard: '" << result.opts.cpp_standard << "' (expected: " << trust::cppStandardSpellingList()
                      << ")\n";
        result.exit_code = 1;
        return result;
    }

    // Оставшиеся аргументы: парсер ошибок не оставляет (неизвестные -> exit_code!=0);
    // остаются пустыми.
    result.remaining_args.clear();

    // `-fsingle-file`/`-fno-single-file` управляют режимом явно (single_file_set). Если флаг не
    // задан, при --run (сборка исполняемого файла вне --emit-build-dir) single-file включается по
    // умолчанию: main-обёртка встраивается в тот же .cppt (без отдельного _main.cppt). Явный
    // `-fno-single-file` позволяет вернуться к многофайловой сборке.
    if (!result.opts.single_file_set && result.opts.run && result.opts.shouldCompile() && result.opts.compile_mode == CompileMode::Executable &&
        !result.opts.emit_build_dir_only) {
        result.opts.single_file = true;
    }

    // Warn about compile options being used with emit flags
    if (!result.opts.shouldCompile()) {
        if (!result.opts.temp_dir.empty()) {
            trust::errs() << "warning: --temp-dir is ignored when using emit flags\n";
        }
        if (!result.opts.compiler_options.empty()) {
            trust::errs() << "warning: --options is ignored when using emit flags\n";
        }
        if (result.opts.compile_mode != CompileMode::Executable) {
            trust::errs() << "warning: -c/-a/--shared-lib is ignored when using emit flags\n";
        }
        if (result.opts.run) {
            trust::errs() << "warning: --run is ignored when using emit flags\n";
        }
    }

    // Автовыбор C++-компилятора, если `--compiler` не задан и разбор прошёл (I-02/P-09).
    // Пустой результат не диагностируется здесь (emit-режимы не собирают); builddriver при
    // реальной сборке даст `no C++ compiler found` вместо запуска make по битому пути.
    if (result.opts.compiler.empty()) {
        result.opts.compiler = resolveCppCompiler();
    }

    return result;
}

bool isSpecialExit(const ParseResult& r) {
    return r.opts.help_requested || r.opts.version_requested || r.opts.print_error_codes || !r.opts.explain_code.empty() || r.exit_code != 0;
}

} // namespace trust