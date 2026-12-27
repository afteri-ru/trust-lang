// CLI/use-case команды поверх Pipeline: лексемы, solver, emit, компиляция.
#include "pipeline/commands.hpp"
#include "module_loader/module_loader.hpp"
#include "syntax/module_header.hpp"

#include "pipeline/pipeline.hpp"
#include "session/context.hpp"
#include "pipeline/dsl/dsl.hpp"
#include "pipeline/run/emit_output.hpp"
#include "pipeline/modules/artifacts.hpp"
#include "pipeline/paths/paths.hpp"
#include "pipeline/run/run.hpp"
#include "pipeline/backend/backend_plugin.hpp"
#include "semantic/core/behavioral_modes.hpp"
#include "location/module_name.hpp"
#include "driver/cli.hpp"
#include "driver/codegen_args.hpp"
#include "package/package.hpp"
#include "semantic/solver.hpp"
#include "solver/solver.hpp"
#include "syntax/parser.h"
#include "syntax/term/term.h"
#include "syntax/genlexer.hpp"
#include "utils/error.hpp"
#include "utils/proc/time.hpp"
#include "utils/utils.hpp"

#include <algorithm>
#include <exception>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace trust {
int runLexemesCommand(Context& ctx, const PipelineOpts& opts, MapperFile inputFile) {
    loadDslMacros(ctx, opts);
    // Файл уже загружен (inputFile) - парсим из реального источника.
    trust::ParserServices parseServices = trust::makeParserServices(ctx);
    trust::Parser parser(parseServices);
    trust::TermPtr term = parser.ParseWithSource(inputFile, /*expand_module=*/false);
    dumpTermTree(term, trust::outs());
    if (ctx.diag().errorCount() > 0) {
        return 1;
    }
    return 0;
}

int runEmitLexerCommand(const PipelineOpts& opts) {
    // Вход — описание лексики в формате flex (.l), не TrustLang-источник: генератор читает сам.
    std::string module;
    try {
        module = trust::emitLexerModuleFromFlexFile(opts.input_file);
    } catch (const std::exception& e) {
        trust::errs() << "error: " << e.what() << "\n";
        return 1;
    }
    if (!opts.output_file.empty()) {
        std::ofstream out(opts.output_file, std::ios::binary);
        if (!out) {
            trust::errs() << "error: cannot write '" << opts.output_file << "'\n";
            return 1;
        }
        out << module;
        return out ? 0 : 1;
    }
    trust::outs() << module;
    return 0;
}

int runSolverCommand(Pipeline& pipeline, Context& ctx, const PipelineOpts& opts, MapperFile inputFile) {
    // Конвертация значения из модели z3 в читаемый вид: `#x<hex>` (BitVec) → знаковое десятичное
    // (2's complement по ширине hex-строки); прочее (true/false, массивы) - как есть.
    const auto fmtModelValue = [](std::string_view v) -> std::string {
        if (v.size() >= 2 && v[0] == '#' && v[1] == 'x') {
            uint64_t bits = 0;
            for (std::size_t i = 2; i < v.size(); ++i) {
                const char c = v[i];
                const unsigned d = (c >= '0' && c <= '9')   ? static_cast<unsigned>(c - '0')
                                   : (c >= 'a' && c <= 'f') ? static_cast<unsigned>(c - 'a' + 10)
                                   : (c >= 'A' && c <= 'F') ? static_cast<unsigned>(c - 'A' + 10)
                                                            : 0u;
                bits = (bits << 4) | d;
            }
            const unsigned width = static_cast<unsigned>((v.size() - 2) * 4);
            if (width > 0 && width < 64 && (bits >> (width - 1)) & 1u) {
                // Отрицательное знаковое (2's complement).
                const uint64_t mask = (width == 64) ? ~0ULL : ((1ULL << width) - 1);
                const uint64_t mag = ((~bits & mask) + 1) & mask;
                return "-" + std::to_string(mag);
            }
            return std::to_string(bits);
        }
        return std::string(v);
    };
    {
        const auto smode = semantic::solverModeFromOptions(ctx.opts());
        if (smode == analysis::SolverMode::kExport || smode == analysis::SolverMode::kCalculate) {
            // Назначение артефакта: export - файл `.smt2`, calculate - только в памяти.
            std::filesystem::path outPath;
            if (smode == analysis::SolverMode::kExport) {
                outPath = opts.output_file.empty() ? std::filesystem::path(opts.input_file) : std::filesystem::path(opts.output_file);
                if (opts.output_file.empty()) {
                    outPath.replace_extension(".smt2");
                }
            }
            RunRequest req;
            req.smt = backend::SmtTarget{outPath};
            PipelineResult result = pipeline.run(req, inputFile);
            if (ctx.diag().errorCount() > 0) {
                return 1;
            }
            // Бэкенд запрошен и семантика прошла: артефакт обязан быть произведён.
            EXPECT(result.artifacts.smt.has_value() && "SMT backend requested but produced no artifact");
            const backend::SmtArtifact& smtArtifact = *result.artifacts.smt;
            if (smtArtifact.script.commands.empty()) {
                if (smtArtifact.script.outsideEnvelopeCount > 0) {
                    trust::errs() << "info: check was not performed: " << smtArtifact.script.outsideEnvelopeCount
                                  << " condition(s) outside the verification envelope (--solver-mode=" << analysis::solverModeName(*smode) << ")\n";
                } else {
                    trust::errs() << "info: no contracts to check (--solver-mode=" << analysis::solverModeName(*smode) << ")\n";
                }
                return 0;
            }
            const solver::SmtScript& script = smtArtifact.script;
            if (smode == analysis::SolverMode::kExport) {
                // Файлы `.smt2` и `.smt2.map` записаны Pipeline по SmtTarget::path.
                if (script.outsideEnvelopeCount > 0) {
                    trust::errs() << "info: " << script.outsideEnvelopeCount << " condition(s) outside the verification envelope: not checked\n";
                }
                return smtArtifact.saved ? 0 : 1;
            }
            // calculate: авто-выполнение через SolverInterface (Z3 при WITH_SOLVER, иначе stub).
            if (script.outsideEnvelopeCount > 0) {
                trust::errs() << "info: " << script.outsideEnvelopeCount << " condition(s) outside the verification envelope: not checked\n";
            }
            // Условий проверки может не остаться (всё вне области): check-sat в скрипте нет —
            // это не «решатель недоступен», а отсутствие целей.
            const bool hasGoal = std::any_of(script.commands.begin(), script.commands.end(),
                                             [](const solver::SmtCommand& command) { return command.kind == solver::SmtCommandKind::kCheckSat; });
            if (!hasGoal) {
                trust::errs() << "info: no verification conditions (--solver-mode=" << analysis::solverModeName(*smode) << ")\n";
                return 0;
            }
            std::vector<std::pair<std::string, std::string>> model;
            const backend::SmtOps* ops = pipeline.backendRegistry().tryOps<backend::SmtOps>(backend::BackendId::Smt);
            if (ops == nullptr) {
                return 1;
            }
            solver::VerificationReport report;
            const solver::SolverResult sr = ops->solverRun(script, &model, &report);
            // Привязка нарушения к источнику: `file:line`, где построено условие проверки.
            const auto goalLocation = [&ctx](MapperRange range) -> std::string {
                if (range.begin.isInvalid()) {
                    return "<unknown>";
                }
                const auto pos = ctx.source().lineColumn(range.begin);
                return std::string(ctx.source().filename(range.begin.fileIdx())) + ":" + std::to_string(pos.line);
            };
            trust::errs() << "contract verification: " << analysis::solverModeName(*smode);
            switch (sr) {
            case solver::SolverResult::kSat:
                trust::errs() << " -> VIOLATION FOUND (sat)\n";
                for (const auto& check : report.checks) {
                    if (check.result != solver::SolverResult::kSat) {
                        continue;
                    }
                    trust::errs() << "  " << goalLocation(check.srcRange) << ": "
                                  << (check.kind.has_value() ? solver::vcObligationLabel(*check.kind) : std::string_view("condition")) << " does not hold\n";
                    for (const auto& [nm, val] : check.model) {
                        trust::errs() << "    " << nm << " = " << fmtModelValue(val) << "\n";
                    }
                }
                return 1;
            case solver::SolverResult::kUnsat:
                trust::errs() << " -> no violations found, check passed (unsat)\n";
                return 0;
            case solver::SolverResult::kUnknown:
                trust::errs() << " -> could not verify: solver returned unknown\n";
                return 2;
            case solver::SolverResult::kError:
            case solver::SolverResult::kUnsupported:
            default:
                trust::errs() << " -> check was not performed: solver is unavailable (WITH_SOLVER=OFF)\n";
                return 2;
            }
        }
    }
    FAULT("runSolverCommand requires --solver-mode=export|calculate");
}

int Pipeline::emitCppToStdout(MapperFile inputFile) {
    // TL-010: `--emit-public-header` относится к сборке библиотеки (`-a`/`-c`) и НЕ применим к
    // `--emit-cpp` (который печатает одну TU): отказ явный (fail-closed [diag.fail-closed]), без тихого no-op.
    if (!m_opts.emit_public_header_dir.empty()) {
        trust::errs() << "error: --emit-public-header is not applicable to --emit-cpp; "
                         "build a library (-a/-c) to emit public headers\n";
        return 1;
    }
    auto result = runCppToFile(inputFile);
    if (!result.has_value()) {
        return 1;
    }
    // Текст TU ссылается на заголовки импортируемых модулей (`#include "<enc>.hppt"`):
    // материализуем их в build-каталог, чтобы вывод `--emit-cpp` был компилируемым.
    ModuleOutputs modules = generateModuleOutputs(result->mainModuleIndex, *result->semantics, result->representations ? &*result->representations : nullptr,
                                                  result->hirNodes ? &*result->hirNodes : nullptr);
    if (!modules.ok) {
        return 1;
    }
    // `--emit-cpp` печатает одну TU. Одно-модульный пакет печатается самодостаточной TU
    // (объявления+тела, старый single-TU layout); много-модульный — телом пакетного `.cppt`
    // (объявления — в пакетном заголовке, который клиент включает). Файловые артефакты всегда
    // разделены: `.hppt` (объявления один раз) + `.cppt` (`#include "<pkg>.hppt"` + тела).
    std::size_t programModules = 0;
    for (const ModuleArtifact& artifact : moduleArtifactSet(loader(), m_opts, result->mainModuleIndex)) {
        if (!artifact.isStdlib) {
            ++programModules;
        }
    }
    std::string printed;
    if (programModules <= 1) {
        const backend::CppCodegenOps* cppOps = m_registry.tryOps<backend::CppCodegenOps>(backend::BackendId::Cpp);
        if (cppOps == nullptr) {
            return 1;
        }
        MapperFile printIdx = m_ctx.source().addOutput("emit.cpp", true);
        if (printIdx.isInvalid()) {
            return 1;
        }
        backend::BackendServices services{m_ctx.runServices(), m_opts, m_ctx.declCppFacts()};
        const analysis::BehavioralModes modes = semantic::behavioralModesFromOptions(m_ctx.opts());
        const PackageHeaders headers = packageHeaders(loader(), m_opts, result->mainModuleIndex);
        const PackageHeaderNameContext headerCtx{&headers, &loader()};
        const backend::PackageHeaderResolver resolver{&headerCtx, &packageHeaderNameOf};
        backend::CppPackageUnit unit;
        unit.module = result->mainModuleIndex;
        unit.hir = &*result->hirNodes;
        unit.isMain = true;
        unit.headerInput = buildCppHeaderInput(loader(), *result->semantics, result->mainModuleIndex, {},
                                               m_opts.single_file && !moduleHasEntryFunction(loader(), result->mainModuleIndex));
        std::vector<backend::CppPackageUnit> units;
        units.push_back(std::move(unit));
        const backend::StageContext stageCtx{.hir = &*result->hirNodes, .mir = nullptr, .modes = modes, .mainModuleIndex = result->mainModuleIndex};
        backend::CppPackageRequest request;
        request.stage = &stageCtx;
        request.representations = result->representations ? &*result->representations : nullptr;
        request.packageHeaderOf = &resolver;
        request.cpptIdx = printIdx;
        request.units = &units;
        request.standalone = true;
        if (m_opts.single_file) {
            request.entryFunctionName = moduleEntryIdent(loader().moduleLogicalName(result->mainModuleIndex));
        }
        m_ctx.source().suppressMapping();
        cppOps->generatePackage(services, request);
        m_ctx.source().resumeMapping();
        if (m_ctx.diag().errorCount() > 0) {
            return 1;
        }
        printed = m_ctx.source().outputResult(printIdx);
        printed = utils::generatedCppPreamble(TRUST_VERSION_FULL, codegenArgsRecord(m_opts)) + printed;
    } else {
        printed = m_ctx.source().outputResult(result->artifacts.cpp->index);
    }
    // `-o <file>` задан → пишем единицу трансляции в файл; иначе — в stdout (default).
    if (!m_opts.output_file.empty()) {
        std::ofstream out(m_opts.output_file, std::ios::binary);
        if (!out) {
            trust::errs() << "error: cannot open output file: " << m_opts.output_file << "\n";
            return 1;
        }
        out << printed;
        return out ? 0 : 1;
    }
    trust::outs() << printed;
    return 0;
}

int Pipeline::emitLlvmToStdout(MapperFile inputFile) {
    RunRequest req;
    req.llvm = backend::LlvmTarget{};
    PipelineResult result = run(req, inputFile);
    if (!result.isValid() || m_ctx.diag().errorCount() > 0 || !result.artifacts.llvm) {
        return 1;
    }
    const std::string& ir = result.artifacts.llvm->ir;
    if (!m_opts.output_file.empty()) {
        std::ofstream out(m_opts.output_file, std::ios::binary);
        if (!out) {
            trust::errs() << "error: cannot open output file: " << m_opts.output_file << "\n";
            return 1;
        }
        out << ir;
        return out ? 0 : 1;
    }
    trust::outs() << ir;
    return 0;
}

namespace {

/// Путь для вывода правил: относительный от cwd (стабильный и переносимый вид).
std::string depPath(const std::filesystem::path& path) {
    std::error_code ec;
    const std::filesystem::path rel = std::filesystem::relative(path, std::filesystem::current_path(), ec);
    return ec ? path.string() : rel.generic_string();
}

/// Одна строка правила make: `target: dep...` (зависимости уникальны и отсортированы).
void printMakeRule(const std::string& target, std::vector<std::string> deps) {
    std::sort(deps.begin(), deps.end());
    deps.erase(std::unique(deps.begin(), deps.end()), deps.end());
    trust::outs() << target << ":";
    for (const std::string& dep : deps) {
        trust::outs() << ' ' << dep;
    }
    trust::outs() << "\n";
}

} // namespace

int Pipeline::emitModuleDepsToStdout(MapperFile inputFile) {
    // Граф строится по загруженным файлам: нужен только разбор (импорты резолвит парсер).
    RunRequest req = RunRequest::analysis();
    req.steps = FrontendSteps::ParseAST;
    PipelineResult result = run(req, inputFile);
    if (!result.isValid() || m_ctx.diag().errorCount() > 0) {
        return 1;
    }
    const ModuleIndex mainIdx = result.mainModuleIndex;

    // Заголовок `.hppt` получает КАЖДЫЙ загруженный модуль (в т.ч. declaration-only: его интерфейс
    // самостоятелен). `.cppt` — только модули с out-of-line определениями. Набор артефактов —
    // ОДНА проекция (`moduleArtifactSet`), её же использует генерация: граф и артефакты не расходятся.
    // Зависимости транзитивны по построению: заголовок модуля подключает заголовки своих импортов,
    // поэтому артефакт зависит от ВСЕХ источников/заголовков компиляции и архивов пакетов (та же
    // грубая модель, что у главного `.cppt`) — иначе изменение интерфейса глубокого модуля даёт
    // stale build.
    const std::vector<ModuleArtifact> artifacts = moduleArtifactSet(loader(), m_opts, mainIdx);
    const std::filesystem::path buildDir = computeBuildDir(m_opts);
    const std::filesystem::path programHeader = rootModuleHeaderPath(buildDir, loader().moduleLogicalName(mainIdx));
    const std::filesystem::path stdlibHeader = computeStdlibHpptPath(m_opts);
    const std::filesystem::path programCppt = computeCpptPath(m_opts);
    const std::filesystem::path stdlibCppt = computeStdlibCpptPath(m_opts);
    std::vector<std::string> allSources;
    allSources.reserve(artifacts.size());
    bool anyStdlib = false;
    bool anyStdlibOutOfLine = false;
    for (const ModuleArtifact& artifact : artifacts) {
        allSources.push_back(depPath(artifact.sourcePath));
        // Главный модуль тоже в пакете program (его `.cppt` — основной TU).
        if (artifact.isStdlib) {
            anyStdlib = true;
            anyStdlibOutOfLine = anyStdlibOutOfLine || artifact.hasOutOfLine;
        }
    }
    std::vector<std::string> packageDeps;
    for (const auto& archive : programDependencyArchives(loader(), m_opts)) {
        packageDeps.push_back(depPath(archive));
    }
    // Общая часть зависимостей пакетов: источники модулей + архивы пакетов (+ входной файл).
    std::vector<std::string> baseDeps{depPath(m_opts.input_file)};
    baseDeps.insert(baseDeps.end(), allSources.begin(), allSources.end());
    baseDeps.insert(baseDeps.end(), packageDeps.begin(), packageDeps.end());

    // Заголовок пакета program зависит от всех источников/пакетов.
    printMakeRule(depPath(programHeader), baseDeps);
    // Главный TU программы (main + тела пользовательских модулей) зависит от своего заголовка.
    {
        std::vector<std::string> deps = baseDeps;
        deps.push_back(depPath(programHeader));
        printMakeRule(depPath(programCppt), std::move(deps));
    }
    // Пакет stdlib (при наличии модулей): заголовок + отдельный `.cppt`.
    if (anyStdlib) {
        printMakeRule(depPath(stdlibHeader), baseDeps);
        if (anyStdlibOutOfLine) {
            std::vector<std::string> deps = baseDeps;
            deps.push_back(depPath(stdlibHeader));
            printMakeRule(depPath(stdlibCppt), std::move(deps));
        }
    }
    return 0;
}

int runOtherEmitCommand(Pipeline& pipeline, Context& ctx, const PipelineOpts& opts, MapperFile inputFile) {
    RunRequest req = RunRequest::analysis();
    req.steps = FrontendSteps::ParseAST;
    PipelineResult result = pipeline.run(req, inputFile);
    if (!result.isValid()) {
        return 1;
    }
    // Диагностические emit-режимы завершаются ошибкой при наличии ошибок парсинга
    // (аналог -fsyntax-only в clang): выходной поток может быть неполным, а тесты
    // `%not %trust --emit-...` должны видеть ненулевой код возврата.
    if (ctx.diag().errorCount() > 0) {
        return 1;
    }
    return printEmitOutput(opts, ctx, result);
}

} // namespace trust
