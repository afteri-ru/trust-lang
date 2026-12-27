#pragma once

#include "diag/flag_ids.hpp"

#include <cstddef>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace trust {
class Options;
struct ParseResult;

enum class CliCategory { General, InputOutput, CompileModel, Linking, Toolchain, ProjectSpecific, Formatting };

/// Заголовок группы в grouped-help.
inline std::string_view cliCategoryName(CliCategory c) {
    switch (c) {
    case CliCategory::General:
        return "General";
    case CliCategory::InputOutput:
        return "Input & Output";
    case CliCategory::CompileModel:
        return "Compilation model";
    case CliCategory::Linking:
        return "Linking";
    case CliCategory::Toolchain:
        return "Toolchain";
    case CliCategory::ProjectSpecific:
        return "Project-specific";
    case CliCategory::Formatting:
        return "Formatting";
    }
    return {};
}

enum class CliOpt {
    Flag,
    Value,
    ValueList,
    /// Необязательное значение, ТОЛЬКО через `=`; следующий токен не потребляется.
    OptionalValue,
};

// Таблица опций arity-aware парсера драйвера; реестр диагностик сюда НЕ входит (он отдельно).
struct DriverOption {
    int id;                 ///< значение enum потребителя
    std::string name;       ///< длинное имя без "--"
    std::string short_name; ///< короткая форма без "-" ("" если нет)
    CliOpt kind;
    std::string type; ///< плейсхолдер значения для справки ("" для Flag)
    std::string help;
    CliCategory category;
};

/// Колбэк применения опции: id, value (для Flag value пуст; для Value/ValueList - значение).
/// Должен вернуть true при успехе, false при ошибке (сообщение печатает потребитель).
using ApplyOptionFn = std::function<bool(int id, const std::string& value)>;

/// Общий arity-aware парсер драйвера: разбирает args по table, вызывает apply.
/// Возвращает сообщение об ошибке (пусто = успех). Позиционные -> input_file (первый).
/// -W<diagnostics> -> diag_args (применяются позже через applyDiagnostics).
inline std::string parseDriverArgs(std::span<std::string> args, std::span<const DriverOption> table, const ApplyOptionFn& apply,
                                   std::vector<std::string>& diag_args, std::string& input_file, bool& diag_help_requested,
                                   std::vector<std::string>* analysis_passthrough = nullptr, std::vector<std::string>* run_args = nullptr) {
    auto findLong = [&](const std::string& name) -> const DriverOption* {
        for (const auto& o : table) {
            if (o.name == name) {
                return &o;
            }
        }
        return nullptr;
    };
    auto findShort = [&](char c) -> const DriverOption* {
        for (const auto& o : table) {
            if (o.short_name.size() == 1 && o.short_name[0] == c) {
                return &o;
            }
            if (o.name.size() == 1 && o.name[0] == c) {
                return &o;
            }
        }
        return nullptr;
    };
    bool positional_only = false;
    for (std::size_t i = 1; i < args.size(); ++i) {
        const std::string& tok = args[i];
        if (positional_only) {
            if (input_file.empty()) {
                input_file = tok;
            } else if (run_args) {
                run_args->push_back(tok); // --run: аргументы программы после входного файла
            } else {
                return "unexpected extra argument '" + tok + "'";
            }
            continue;
        }
        if (tok == "--") {
            positional_only = true;
            continue;
        }
        // Префикс `--trust:` — зарезервированный канал СИСТЕМНЫХ опций рантайма (напр.
        // `--trust:tensor-device=cpu|cuda[:N]`). Это аргументы ПРОГРАММЫ, а не компилятора:
        // передаются в run_args, где обёртка main выделяет их ДО аргументов программы.
        if (tok.rfind("--trust:", 0) == 0) {
            if (run_args) {
                run_args->push_back(tok);
                continue;
            }
            return "system option '" + tok + "' requires --run";
        }
        if (tok.size() >= 2 && tok[0] == '-' && tok[1] == '-') {
            const std::string body = tok.substr(2);
            const std::string::size_type eq = body.find('=');
            const std::string name = (eq == std::string::npos) ? body : body.substr(0, eq);
            const bool has_val = eq != std::string::npos;
            const DriverOption* o = findLong(name);
            if (!o) {
                // Неизвестная длинная опция: если включён analysis_passthrough (trust-lsp) -
                // собираем как ОБЩУЮ опцию анализа (разбирается позже центрально applyAnalysisArgs);
                // иначе (trust) - ошибка. Форма `--name=value` (стандарт для общих опций).
                if (analysis_passthrough) {
                    analysis_passthrough->push_back(tok);
                    continue;
                }
                return "unknown option '--" + name + "'";
            }
            if (o->kind == CliOpt::Flag) {
                if (has_val) {
                    return "option '--" + name + "' does not take a value";
                }
                if (!apply(o->id, {})) {
                    return "invalid value for option '--" + name + "'";
                }
            } else if (o->kind == CliOpt::OptionalValue) {
                // Необязательное значение - только через =; следующий токен не потребляется.
                const std::string v = has_val ? body.substr(eq + 1) : std::string{};
                if (!apply(o->id, v)) {
                    return "invalid value for option '--" + name + "'";
                }
            } else {
                std::string v = has_val ? body.substr(eq + 1) : std::string{};
                if (!has_val) {
                    if (i + 1 >= args.size()) {
                        return "option '--" + name + "' requires a value";
                    }
                    v = args[++i];
                }
                if (!apply(o->id, v)) {
                    return "invalid value for option '--" + name + "'";
                }
            }
        } else if (tok.size() >= 2 && tok[0] == '-') {
            if (tok[1] == 'f' && tok.size() >= 3) {
                // Поведенческая опция по конвенции компиляторов (gcc/clang):
                //   -f<name>            включает булев флаг, -fno-<name> выключает;
                //   -f<name>=<value>    задаёт значение небулевой опции (напр. -ferror-limit=20,
                //                       -fsync-deadlock=5s).
                std::string fbody = tok.substr(2);
                bool fnegated = false;
                if (fbody.rfind("no-", 0) == 0) {
                    fnegated = true;
                    fbody = fbody.substr(3);
                }
                const std::string::size_type feq = fbody.find('=');
                const bool fhas_val = feq != std::string::npos;
                const std::string fname = fhas_val ? fbody.substr(0, feq) : fbody;
                const std::string fvalue = fhas_val ? fbody.substr(feq + 1) : std::string{};
                const DriverOption* fo = findLong(fname);
                if (!fo) {
                    // Неизвестный -f флаг: при analysis_passthrough (trust-lsp) - общая опция
                    // анализа (напр. -fsolver-loop-unroll), разбирается центрально applyAnalysisArgs.
                    if (analysis_passthrough) {
                        analysis_passthrough->push_back(tok);
                        continue;
                    }
                    return "unknown option '" + diag::boolFlagSpelling(fname, !fnegated) + "'";
                }
                if (fo->kind == CliOpt::Flag) {
                    if (fhas_val) {
                        return "option '" + diag::boolFlagSpelling(fname, true) + "' does not take a value";
                    }
                    if (!apply(fo->id, fnegated ? "off" : "on")) {
                        return "invalid value for option '" + diag::boolFlagSpelling(fname, !fnegated) + "'";
                    }
                } else {
                    if (fnegated) {
                        return "option '" + diag::boolFlagSpelling(fname, false) + "' is not a boolean flag";
                    }
                    if (!fhas_val) {
                        return "option '" + diag::boolFlagSpelling(fname, true) + "' requires a value ('" + diag::boolFlagSpelling(fname, true) + "=<value>')";
                    }
                    if (!apply(fo->id, fvalue)) {
                        return "invalid value for option '" + diag::boolFlagSpelling(fname, true) + "'";
                    }
                }
                continue;
            }
            if (tok[1] == 'W') {
                // Команды справки `-Whelp` / `-Whelp-dsl` / `-Whelp-dsl-full` / `-Whelp-predef-macros` /
                // `-Whelp-check-areas`: ранний сигнал для пропуска проверки входного файла
                // (печать - в приложении; `-Whelp` печатается через Options, макро-справки - в trustc.cpp).
                diag_args.push_back(tok);
                if (tok == "-Whelp" || tok == "-Whelp-dsl" || tok == "-Whelp-dsl-full" || tok == "-Whelp-predef-macros" || tok == "-Whelp-check-areas" ||
                    tok == "-Whelp-reflect" || tok == "-Whelp-keywords") {
                    diag_help_requested = true;
                }
                continue;
            }
            const char c = tok[1];
            const DriverOption* o = findShort(c);
            if (!o) {
                return "unknown option '-" + std::string(1, c) + "'";
            }
            const std::string rest = tok.substr(2);
            if (o->kind == CliOpt::Flag) {
                if (!rest.empty()) {
                    return "option '-" + std::string(1, c) + "' does not take a value";
                }
                if (!apply(o->id, {})) {
                    return "invalid value for option '-" + std::string(1, c) + "'";
                }
            } else {
                std::string v = rest;
                if (v.empty()) {
                    if (i + 1 >= args.size()) {
                        return "option '-" + std::string(1, c) + "' requires a value";
                    }
                    v = args[++i];
                }
                if (!apply(o->id, v)) {
                    return "invalid value for option '-" + std::string(1, c) + "'";
                }
            }
        } else {
            if (input_file.empty()) {
                input_file = tok;
            } else if (run_args) {
                run_args->push_back(tok); // --run: аргументы программы после входного файла
            } else {
                return "unexpected extra argument '" + tok + "'";
            }
        }
    }
    return {};
}

/// Сгруппированная по категориям справка по таблице опций.
inline std::string driverHelp(std::span<const DriverOption> table) {
    std::string out;
    out += "Options:\n";
    const CliCategory cats[] = {CliCategory::General,   CliCategory::InputOutput,     CliCategory::CompileModel, CliCategory::Linking,
                                CliCategory::Toolchain, CliCategory::ProjectSpecific, CliCategory::Formatting};
    for (CliCategory cat : cats) {
        out += "\n" + std::string(cliCategoryName(cat)) + ":\n";
        for (const auto& o : table) {
            if (o.category != cat) {
                continue;
            }
            const std::string arg = o.type.empty() ? "" : " <" + o.type + ">";
            if (o.name == "input") {
                out += "  input\n";
            } else if (o.name.size() == 1) {
                out += "  -" + o.name + arg + "\n";
            } else {
                std::string flags = "--" + o.name + arg;
                if (!o.short_name.empty()) {
                    flags = "-" + o.short_name + arg + ", " + flags;
                }
                out += "  " + flags + "  " + o.help + "\n";
            }
        }
    }
    out += "\nDiagnostics: use `-Whelp` to list all diagnostics and -Wall/-Wextra/-Werror.\n";
    out += "Macro help: use `-Whelp-dsl` (DSL macros) or `-Whelp-dsl-full` (with full doc comments) or `-Whelp-predef-macros` (predefined @_..._ macros).\n";
    out += "Areas: use `-Whelp-check-areas` (syntactic areas for @_CHECK_AREA_).\n";
    out += "Compiler builtins: use `-Whelp-reflect` (static reflection builtins, name form `_<имя>_`).\n";
    out += "Keywords: use `-Whelp-keywords` (effective keywords usable without `@`).\n";

    return out;
}

// Подкоманда `server[=<port>]` (trust-lsp / trust-dap): не опция драйвера. Находит и удаляет её из
// args; порт = default_port при отсутствии `=`. false, если подкоманда не задана (args не изменяется).
inline bool extractServerCommand(std::vector<std::string>& args, int& out_port, int default_port) {
    for (std::size_t i = 1; i < args.size(); ++i) {
        if (args[i].rfind("server", 0) == 0) {
            const std::string::size_type eq = args[i].find('=');
            out_port = (eq == std::string::npos) ? default_port : std::stoi(args[i].substr(eq + 1));
            args.erase(args.begin() + static_cast<std::ptrdiff_t>(i));
            return true;
        }
    }
    return false;
}

/// Общие опции АНАЛИЗА: ЕДИНЫЙ источник имён/арности/help/категорий; id каждой опции передаёт
/// бинарник (значение своего enum). Обрабатываются центрально (analysis_options.hpp).
inline std::vector<DriverOption> commonAnalysisOptions(int solverModeId, int keywordsId, int solverLoopUnrollId, int stackCheckId = -1,
                                                       int stackCheckReserveId = -1, int stackCheckFunctionsId = -1, int verifyId = -1,
                                                       int runtimeTypeInfoId = -1, int methodTablesId = -1, int reflectionId = -1) {
    std::vector<DriverOption> opts = {
        {solverModeId, "solver-mode", "", CliOpt::Value, "mode",
         "Behavior for trust conditions (pre/post-conditions and assertions): "
         "assert | export | calculate. Not a diagnostic (severity of the presence warning is -Wsolver).\n"
         "  assert    - insert runtime checks (_abort_) on the given conditions\n"
         "  export    - generate a file for the z3 solver (.smt2 + .smt2.map)\n"
         "  calculate - generate the file and run it via Z3, reporting sat/unsat + counterexample",
         CliCategory::ProjectSpecific},
        {keywordsId, "keywords", "", CliOpt::Value, "list",
         "Macro names allowed without the '@' sigil (comma-separated, no spaces); "
         "suppresses the -Wsigil warning and treats them like keywords in the formatter",
         CliCategory::Formatting},
        {solverLoopUnrollId, "solver-loop-unroll", "", CliOpt::Flag, "",
         "Unroll loops without an invariant (bounded; behavioral, not a diagnostic). Default: off; "
         "loops without an invariant or unroll emit a -Wsolver-loop diagnostic instead.",
         CliCategory::ProjectSpecific},
    };
    if (stackCheckId >= 0) {
        opts.push_back({stackCheckId, "stack-check", "", CliOpt::Value, "mode",
                        "Stack overflow protection mode: off | explicit | recursion | auto (default: explicit). "
                        "Not a diagnostic; toggled also via -Wstack-check=<mode> and @_OPTION_(\"stack-check\", ...).\n"
                        "  off       - disabled (attributes/macros are no-ops)\n"
                        "  explicit  - checks only for functions marked @[stack_check@]/@[stack_check(N)@] and trust_stack_check functions\n"
                        "  recursion - like explicit + -Wstack-check-infer diagnostic for unguarded recursive functions\n"
                        "  auto      - like explicit + auto-mark recursive functions",
                        CliCategory::ProjectSpecific});
    }
    if (stackCheckReserveId >= 0) {
        opts.push_back({stackCheckReserveId, "stack-check-reserve", "", CliOpt::Value, "bytes",
                        "Minimum stack reserve (bytes) for exception handling, added to all stack checks; "
                        "empty = runtime default (8192). Also settable via @_OPTION_(\"stack-check-reserve\", ...).",
                        CliCategory::ProjectSpecific});
    }
    if (verifyId >= 0) {
        opts.push_back({verifyId, "verify", "", CliOpt::Value, "mode",
                        "Proof gate: 'all' requires EVERY proof obligation to be proved; writes a "
                        "deterministic <input>.trustcert. Unproved obligations are errors (not warnings).",
                        CliCategory::ProjectSpecific});
    }
    if (stackCheckFunctionsId >= 0) {
        opts.push_back({stackCheckFunctionsId, "stack-check-functions", "", CliOpt::Value, "names",
                        "Comma-separated function names limiting the automatic stack limit (m_stack_limit from "
                        ".stack_sizes); empty = all functions; a name not declared in this unit is emitted verbatim "
                        "as an external linker symbol (-Wstack-check-fn-symbol). "
                        "Also settable via @_OPTION_(\"stack-check-functions\", ...).",
                        CliCategory::ProjectSpecific});
    }
    if (runtimeTypeInfoId >= 0) {
        opts.push_back({runtimeTypeInfoId, std::string(diag::flag_id::kRuntimeTypeInfo), "", CliOpt::Flag, "",
                        "Use runtime type information for dynamic type checks (RTTI/descriptors). "
                        "Disabled: dynamic '~' is a compile-time error. Behavioral flag, not a diagnostic.",
                        CliCategory::ProjectSpecific});
    }
    if (methodTablesId >= 0) {
        opts.push_back({methodTablesId, std::string(diag::flag_id::kMethodTables), "", CliOpt::Flag, "",
                        "Emit runtime method tables for dynamic interface checks ('<~'/'<~~'). "
                        "Disabled: dynamic interface checks are a compile-time error. Behavioral flag, not a diagnostic.",
                        CliCategory::ProjectSpecific});
    }
    if (reflectionId >= 0) {
        opts.push_back({reflectionId, std::string(diag::flag_id::kReflection), "", CliOpt::Flag, "",
                        "Opt-in runtime type-name index for a string type variable (e.g. x ~ name). "
                        "Disabled: a string type name is a compile-time error. Behavioral flag, not a diagnostic.",
                        CliCategory::ProjectSpecific});
    }
    return opts;
}

/// Разбирает CLI-аргументы по таблице DriverOption (arity-aware). -W<diagnostics> собираются в
/// result.diag_args (применяются позже через applyDiagnostics). Позиционные накапливаются отдельно
/// (первый - входной файл) и НЕ поглощаются опциями-списками; при ошибке result заполнен частично,
/// печать - обязанность вызывающего.
std::string parseDriverArgs(trust::ParseResult& result, std::span<std::string> args);

std::string driverHelp();

/// Имена driver-опций (--<long>, -<short>) для shell-completion (`trustc --complete-options`).
std::vector<std::string> driverOptionTokens();

/// Имена driver-опций со значением-файлом/путём (type ∈ {file,dir,path}) для `--complete-files`.
std::vector<std::string> driverFileValueTokens();

/// Единая точка применения CLI-диагностик; останавливается на первом не -W аргументе.
/// При `-Whelp` устанавливает opts.helpRequested() == true.
std::span<char*> applyDiagnostics(Options& opts, std::span<char*> args);

} // namespace trust
