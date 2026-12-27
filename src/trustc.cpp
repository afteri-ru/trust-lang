// src/trust.cpp - точка входа в компилятор/транспилятор Trust
#include "pipeline/pipeline.hpp"
#include "pipeline/backend/backend_plugin.hpp"
#include "pipeline/backend_loader.hpp"
#include "pipeline/cli.hpp"
#include "pipeline/commands.hpp"
#include "builddriver/build.hpp"
#include "driver/cli.hpp"
#include "driver/project_config.hpp"
#include "driver/analysis_options.hpp"
#include "diag/diag_formatter.hpp"
#include "formatter/command.hpp"
#include "formatter/format.hpp"
#include "package/package.hpp"
#include "semantic/solver.hpp"
#include "session/context.hpp"
#include "diag/diag.hpp"
#include "types/reflect.hpp"
#include "trust/version.h"
#include "utils/error.hpp"
#include "utils/ice.hpp"
#include "utils/utils.hpp"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <map>
#include <ostream>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

// ЕДИНСТВЕННЫЕ источники списков предопределённых макросов/прагм (см. include/syntax/MEMORY.md):
// из них ниже генерируются таблицы имён/описаний для справки `-Whelp-predef-macros`.
#include "syntax/predef_macro_x.hpp"
#include "syntax/pragma_macro_x.hpp"
#include "syntax/check_area.hpp"

namespace trust {
namespace {

// Снимает с строки док-комментария служебный маркер (## / ##< / # / // / /// / ///<) и крайние
// пробелы, чтобы в справке не было служебных символов. Пустая строка, если после снятия пусто.
std::string stripDocMarker(std::string_view line) {
    auto isSpace = [](unsigned char c) { return std::isspace(c) != 0; };
    std::size_t b = 0, e = line.size();
    while (b < e && isSpace(static_cast<unsigned char>(line[b]))) {
        ++b;
    }
    while (e > b && isSpace(static_cast<unsigned char>(line[e - 1]))) {
        --e;
    }
    if (b < e && line[b] == '#') { // ##, ##<, # ...
        while (b < e && line[b] == '#') {
            ++b;
        }
        if (b < e && line[b] == '<') { // хвостовая форма `##<`
            ++b;
        }
    } else if (e - b >= 2 && line.substr(b, 2) == "//") { // //, ///, ///<
        b += 2;
        if (b < e && line[b] == '/') {
            ++b;
        }
        if (b < e && line[b] == '<') { // хвостовая форма `///<`
            ++b;
        }
    }
    while (b < e && isSpace(static_cast<unsigned char>(line[b]))) {
        ++b;
    }
    return std::string(line.substr(b, e - b));
}

// Первая непустая строка документа макроса. Док-комментарий может быть многострочным — в
// справку `-Whelp-dsl` выводится только первая строка (см. задачу «первая строка документирующего
// комментария»).
std::string firstDocLine(std::string_view doc) {
    return stripDocMarker(doc.substr(0, doc.find('\n')));
}

// Полный текст дока (для `-Whelp-dsl-full`): маркер снимается с КАЖДОЙ строки, пустые строки
// отбрасываются, строки соединяются '\n'.
std::string fullDoc(std::string_view doc) {
    std::string out;
    std::size_t pos = 0;
    while (pos <= doc.size()) {
        const std::size_t nl = doc.find('\n', pos);
        const std::string_view line = (nl == std::string_view::npos) ? doc.substr(pos) : doc.substr(pos, nl - pos);
        const std::string stripped = stripDocMarker(line);
        if (!stripped.empty()) {
            if (!out.empty()) {
                out += "\n";
            }
            out += stripped;
        }
        if (nl == std::string_view::npos) {
            break;
        }
        pos = nl + 1;
    }
    return out;
}

// Предопределённые макросы вида @_..._ (value + context + pragma). Таблицы генерируются
// здесь из x-macro заголовков (единый источник списков, см. include/syntax/MEMORY.md), чтобы
// trust.cpp не зависел от parser.yy.h (генер. bison) через include/syntax/predef_macro.hpp.
// Сортировка по имени.
bool predefMacroShape(std::string_view text) {
    return text.size() > 3 && text.starts_with("@_") && text.ends_with("_");
}
std::vector<std::pair<std::string, std::string>> predefMacroHelpEntries() {
    std::vector<std::pair<std::string, std::string>> out;
    // value-макросы (@_TRUST_VERSION_*__, @_FILE_, ...).
    {
        constexpr struct {
            const char* name;
            const char* desc;
        } k[] = {
#define X(Name, Str, Desc) {Str, Desc},
            TRUST_VALUE_MACROS(X)
#undef X
        };
        for (const auto& e : k) {
            if (predefMacroShape(e.name)) {
                out.emplace_back(e.name, e.desc);
            }
        }
    }
    // context-макросы (@_CLASS_, @_NAMESPACE_, @_FUNCTION_, @_MODULE_NAME_, ...).
    {
        constexpr struct {
            const char* name;
            const char* desc;
        } k[] = {
#define X(Name, Str, Desc) {Str, Desc},
            TRUST_CONTEXT_MACROS(X)
#undef X
        };
        for (const auto& e : k) {
            if (predefMacroShape(e.name)) {
                out.emplace_back(e.name, e.desc);
            }
        }
    }
    // прагмы (@_OPTION_*, @_PRAGMA_*, @_HYGIENIC_, ...).
    {
        constexpr struct {
            const char* name;
            const char* desc;
        } k[] = {
#define X(Name, Str, Desc) {Str, Desc},
            TRUST_PRAGMA_MACROS(X)
#undef X
        };
        for (const auto& e : k) {
            if (predefMacroShape(e.name)) {
                out.emplace_back(e.name, e.desc);
            }
        }
    }
    std::sort(out.begin(), out.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    return out;
}

// Печать списка макросов загруженного DSL (stdlib/dsl.src или --dsl): имена и доки берём из
// реестра Context::macroDefs() (заполняется recordMacro при разборе DSL) — «из списка
// зарегистрированных макросов». В `-Whelp-dsl` выводится первая строка документирующего
// комментария (## / ##<), в `-Whelp-dsl-full` — весь док.
int printDslMacroHelp(trust::Context& ctx, const trust::PipelineOpts& opts, bool full) {
    trust::Pipeline pipeline(ctx, opts);
    // effectiveKeywords() — публичный метод, который первым делом вызывает приватный
    // loadDslMacros() (уважает --dsl <file> / --no-dsl). Используем его как способ
    // «загрузить DSL в Context», чтобы не дублировать встраивание/логику загрузки.
    pipeline.effectiveKeywords();
    std::ostream& os = trust::outs();
    if (!ctx.macro()) {
        os << "No DSL loaded (--no-dsl).\n";
        return 0;
    }
    // Имя -> док (имя уникально; предпочитаем непустой док при дублях сигнатур).
    std::map<std::string, std::string, std::less<>> macros;
    for (const auto& md : ctx.macroDefs()) {
        auto& doc = macros[std::string(md.name)];
        if (doc.empty()) {
            std::string text = full ? fullDoc(md.documentation) : firstDocLine(md.documentation);
            if (!text.empty()) {
                doc = std::move(text);
            }
        }
    }
    os << (full ? "DSL macros (names from the loaded DSL with their full doc comments):\n"
                : "DSL macros (names from the loaded DSL with the first line of their doc comments):\n");
    for (const auto& [name, doc] : macros) {
        os << "  " << name;
        if (doc.empty()) {
            os << "\n";
            continue;
        }
        const std::size_t nl = doc.find('\n');
        os << "  " << doc.substr(0, nl) << "\n";
        // Продолжение многострочного дока — с отступом под описанием.
        std::size_t pos = (nl == std::string::npos) ? doc.size() : nl + 1;
        while (pos < doc.size()) {
            const std::size_t next = doc.find('\n', pos);
            os << "      " << doc.substr(pos, (next == std::string::npos ? doc.size() : next) - pos) << "\n";
            if (next == std::string::npos) {
                break;
            }
            pos = next + 1;
        }
    }
    return 0;
}

// Печать эффективного списка ключевых слов (макросов, допустимых без '@'): значение
// уважает --keywords, .trust-format и --dsl/--no-dsl (единый владелец — effectiveKeywords).
int printKeywordsHelp(trust::Context& ctx, const trust::PipelineOpts& opts) {
    const std::vector<std::string> keywords = trust::effectiveKeywords(ctx, opts);
    std::ostream& os = trust::outs();
    if (keywords.empty()) {
        os << "No keywords.\n";
        return 0;
    }
    os << "Keywords (effective list, used without '@'):\n";
    for (const std::string& kw : keywords) {
        os << "  " << kw << "\n";
    }
    return 0;
}

// Печать списка предопределённых макросов вида @_..._ с описанием (из x-macro таблиц).
int printPredefMacroHelp() {
    std::ostream& os = trust::outs();
    os << "Predefined macros (@_..._) with their descriptions:\n";
    for (const auto& [name, desc] : predefMacroHelpEntries()) {
        os << "  " << name << "  " << desc << "\n";
    }
    return 0;
}

// Печать встроенных рефлекторов компилятора с описанием (реестр types/reflect; поверхностная форма и
// reserved-дублер — полные аналоги). `_<имя>_` — обозначение семейства, а не имя рефлектора.
int printReflectBuiltinHelp() {
    std::ostream& os = trust::outs();
    os << "Compiler builtins (static reflection) with their descriptions:\n";
    for (std::size_t i = 0; i < trust::reflect::kReflectBuiltinCount; ++i) {
        const auto id = static_cast<trust::reflect::ReflectId>(i);
        os << "  " << trust::reflect::reflectName(id) << " (alias " << trust::reflect::reflectReservedName(id) << ")  " << trust::reflect::reflectDesc(id)
           << "\n";
    }
    return 0;
}

// Список синтаксических областей для `@_CHECK_AREA_` (источник - x-macro TRUST_CHECK_AREAS).
int printCheckAreasHelp() {
    std::ostream& os = trust::outs();
    os << "Syntactic areas checkable via @_CHECK_AREA_ (name [, behavior] [, attr...]):\n";
    for (int i = 0; i < static_cast<int>(AreaKind::Count); ++i) {
        const auto k = static_cast<AreaKind>(i);
        const std::string_view desc = areaKindDesc(k);
        os << "  " << areaKindName(k);
        if (!desc.empty()) {
            os << "  -  " << desc;
        }
        os << "\n";
    }
    os << "\nbehavior: default | ignore | warning | error  (default -> -Wcheck-area=<severity>)\n";
    return 0;
}

} // namespace
} // namespace trust

int main(int argc, char* argv[], char* envp[]) {
    (void)envp;

    // Linux-хешбанг передаёт ВЕСЬ текст после интерпретатора ОДНИМ аргументом
    // (например "--run -Wembed=ignore" - один argv-токен, т.к. ядро не разбивает пробелы).
    // Разбиваем option-аргументы (начинающиеся с '-'), содержащие пробелы, на отдельные токены,
    // чтобы --run и -W опции распознавались корректно. Не-option аргументы (пути) не трогаем.
    std::vector<std::string> argStrs;
    for (int i = 0; i < argc; ++i) {
        std::string a = argv[i];
        if (i > 0 && a.size() > 1 && a[0] == '-' && a.find(' ') != std::string::npos) {
            std::istringstream ss(a);
            std::string tok;
            while (ss >> tok) {
                argStrs.push_back(std::move(tok));
            }
        } else {
            argStrs.push_back(std::move(a));
        }
    }
    std::vector<char*> newArgv;
    newArgv.reserve(argStrs.size());
    for (auto& s : argStrs) {
        newArgv.push_back(s.data());
    }

    // Backend plugins (libtrust-*.so) must be loaded BEFORE parsing and before the first Context:
    // the CLI validates `--backend`/`--emit-llvm` against backend availability, and Context's
    // constructor freezes the diagnostics registry (a plugin's static-init registrar runs at dlopen).
    [[maybe_unused]] trust::backend::BackendBootstrap backend_bootstrap;

    // Парсинг аргументов командной строки
    auto result = trust::parseCommandLine(std::span<char*>(newArgv.data(), newArgv.size()));

    // Help/version/errors - выходим сразу
    if (trust::isSpecialExit(result)) {
        return result.exit_code;
    }

    trust::Context ctx;
    // Формат диагностик: text по умолчанию; json/sarif — машиночитаемый вывод для CI/LSP.
    // Форматтер выбирается ДО первой диагностики (applyAnalysisOptions может отчитываться).
    // Значение `--diagnostics-format` провалидировано в parseCommandLine: невалидное здесь —
    // внутренняя ошибка (ICE), а не тихий fallback на text.
    const std::string_view fmt_name = result.opts.diagnostics_format.empty() ? std::string_view("text") : std::string_view(result.opts.diagnostics_format);
    const auto fmt = trust::diagnosticsFormatFromName(fmt_name);
    EXPECT(fmt.has_value() && "CLI validated --diagnostics-format before Context was created");
    ctx.diag().setFormatter(trust::makeDiagnosticFormatter(*fmt, trust::ToolInfo{std::string_view("TrustLang"), std::string_view(TRUST_VERSION)}));
    // Единая точка применения опций анализа: -W<option> (severity и feature-флаги) +
    // поведенческие флаги (--solver-mode, --keywords, -fsolver-loop-unroll). Реализация -
    // applyAnalysisOptions (include/driver/analysis_options.hpp), общая для trust и trust-lsp.
    // Команды справки печатаются и завершают выполнение:
    //   -Whelp                -> Options::printHelp (диагностики);
    //   -Whelp-dsl            -> список макросов загруженного DSL;
    //   -Whelp-predef-macros  -> список предопределённых макросов @_..._;
    //   -Whelp-keywords       -> эффективный список ключевых слов (без '@').
    {
        try {
            trust::applyAnalysisOptions(ctx.opts(), result);
        } catch (const std::invalid_argument& e) {
            // Неизвестная -W-опция.
            // Диагностика уже выведена в diag(); здесь только конвертируем в код выхода.
            (void)e;
            return 1;
        }
        if (ctx.opts().helpRequested()) {
            switch (ctx.opts().helpTopic()) {
            case trust::Options::HelpTopic::Diagnostics:
                ctx.opts().printHelp(trust::outs());
                return 0;
            case trust::Options::HelpTopic::DslMacros:
                return trust::printDslMacroHelp(ctx, result.opts, /*full=*/false);
            case trust::Options::HelpTopic::DslMacrosFull:
                return trust::printDslMacroHelp(ctx, result.opts, /*full=*/true);
            case trust::Options::HelpTopic::PredefMacros:
                return trust::printPredefMacroHelp();
            case trust::Options::HelpTopic::CheckAreas:
                return trust::printCheckAreasHelp();
            case trust::Options::HelpTopic::ReflectBuiltins:
                return trust::printReflectBuiltinHelp();
            case trust::Options::HelpTopic::Keywords:
                return trust::printKeywordsHelp(ctx, result.opts);
            case trust::Options::HelpTopic::None:
                break;
            }
        }
    }
    const trust::PipelineOpts& opts = result.opts;

    if (opts.format_dump_config) {
        trust::outs() << trust::config::dumpConfig({});
        return 0;
    }
    if (opts.complete_options) {
        for (const std::string& t : trust::driverOptionTokens()) {
            trust::outs() << t << "\n";
        }
        for (const std::string& w : ctx.opts().allWNames()) {
            trust::outs() << w << "\n";
        }
        return 0;
    }
    if (opts.complete_files) {
        for (const std::string& t : trust::driverFileValueTokens()) {
            trust::outs() << t << "\n";
        }
        return 0;
    }
    if (opts.format_requested) {
        try {
            return trust::runFormatCommand(ctx, opts, trust::effectiveKeywords(ctx, opts));
        } catch (const trust::ice::InternalCompilerError&) {
            return 1; // ICE уже напечатан единым каналом; возвращать 0 нельзя
        }
    }
    if (opts.package_requested) {
        if (opts.input_file.empty()) {
            trust::errs() << "error: --package requires a source directory\n";
            return 1;
        }
        return trust::createTrustPackage(opts.input_file, opts.output_file);
    }
    if (opts.extract_requested) {
        if (opts.input_file.empty()) {
            trust::errs() << "error: --extract requires an archive\n";
            return 1;
        }
        return trust::extractTrustPackage(opts.input_file, opts.output_file);
    }

    if (!std::filesystem::exists(opts.input_file)) {
        trust::errs() << "error: input file not found: " << opts.input_file << "\n";
        return 1;
    }
    // `--emit-lexer`: вход — описание лексики (.l), а не TrustLang-источник; отдельный режим до loadFile.
    if (opts.lexer_requested) {
        return trust::runEmitLexerCommand(opts);
    }
    trust::MapperFile inputFile = ctx.source().loadFile(opts.input_file);
    if (opts.verbose) {
        trust::errs() << "info: loaded " << opts.input_file << "\n";
    }

    trust::Pipeline pipeline(ctx, opts);

    if (trust::hasEmitFlag(opts.emit_flags, trust::EmitFlags::LexemesOnly)) {
        return trust::runLexemesCommand(ctx, opts, inputFile);
    }

    try {
        const auto smode = trust::semantic::solverModeFromOptions(ctx.opts());
        if (smode == trust::analysis::SolverMode::kExport || smode == trust::analysis::SolverMode::kCalculate) {
            return trust::runSolverCommand(pipeline, ctx, opts, inputFile);
        }
        if (opts.shouldCompile()) {
            if (opts.emit_module_deps) {
                return pipeline.emitModuleDepsToStdout(inputFile);
            }
            return trust::compileProgram(pipeline, opts, inputFile);
        }
        if (trust::hasEmitFlag(opts.emit_flags, trust::EmitFlags::Llvm)) {
            return pipeline.emitLlvmToStdout(inputFile);
        }
        if (trust::hasEmitFlag(opts.emit_flags, trust::EmitFlags::Cpp)) {
            return pipeline.emitCppToStdout(inputFile);
        }
        return trust::runOtherEmitCommand(pipeline, ctx, opts, inputFile);
    } catch (const trust::ice::InternalCompilerError&) {
        // ICE напечатан единым каналом (id/место/контекст/backtrace) до броска.
        return 1;
    } catch (const trust::FatalError&) {
        // Диагностика уже выведена в diag(); Fatal прерывает выполнение.
        return 1;
    }
}
