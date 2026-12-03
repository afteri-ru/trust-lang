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

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <iostream>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace trust {

namespace {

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

    // Set default compiler from CMake config
    result.opts.compiler = TRUST_DEFAULT_COMPILER;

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

    return result;
}

bool isSpecialExit(const ParseResult& r) {
    return r.opts.help_requested || r.opts.version_requested || r.opts.print_error_codes || !r.opts.explain_code.empty() || r.exit_code != 0;
}

} // namespace trust