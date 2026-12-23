// Реализации фаз декларативного конвейера (см. include/pipeline/run/phases.hpp).
// Единственный оркестратор — `Pipeline::runPhases` (таблица PIPELINE_PHASE_LIST без условий
// реализации); гейты остановки фронтенда владеют фазы, бэкенды — контракт `runBackendStages`.
#include "pipeline/pipeline.hpp"

#include "pipeline/backend/stages.hpp"
#include "pipeline/dsl/dsl.hpp"
#include "pipeline/modules/artifacts.hpp"
#include "pipeline/modules/diag.hpp"
#include "pipeline/modules/symbols.hpp"
#include "pipeline/paths/paths.hpp"
#include "pipeline/run/phases.hpp"

#include "ir/analysis_manager.hpp"
#include "ir/cfg.hpp"
#include "ir/hir_module.hpp"
#include "ir/hir_verify.hpp"
#include "module_loader/import_exports.hpp"
#include "module_loader/module_loader.hpp"
#include "optimize/stage.hpp"
#include "package/package.hpp"
#include "semantic/analysis_api.hpp"
#include "session/context.hpp"
#include "symbols/reference_index.hpp"
#include "pipeline/backend/backend_plugin.hpp"
#include "types/type_read.hpp"
#include "types/type_system.hpp"
#include "ast/declaration_ids.hpp"
#include "utils/build_record.hpp"
#include "utils/hash.hpp"
#include "utils/error.hpp"
#include "utils/utils.hpp"
#include "verify/verify.hpp"

#include <cstddef>
#include <filesystem>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace trust {

void Pipeline::runPhases(SemanticPassRunner& runner, MapperFile inputFile, PhaseRun& run) {
    struct PhaseEntry {
        PhaseKind kind;
        StageOutcome (Pipeline::*fn)(SemanticPassRunner&, MapperFile, PhaseRun&);
    };
    static constexpr PhaseEntry kPhaseEntries[] = {
#define PIPELINE_PHASE_ROW(Name, label, fn) {PhaseKind::Name, &Pipeline::fn},
        PIPELINE_PHASE_LIST(PIPELINE_PHASE_ROW)
#undef PIPELINE_PHASE_ROW
    };
    static_assert(std::size(kPhaseEntries) == static_cast<std::size_t>(PhaseKind::kCount), "PIPELINE_PHASE_LIST must cover every PhaseKind");
    for (const PhaseEntry& entry : kPhaseEntries) {
        if (run.stopped) {
            break; // гейт остановки (ошибки уже диагностированы фазами фронтенда)
        }
        m_current_phase = entry.kind; // ICE-контекст: текущая фаза прогона
        if ((this->*entry.fn)(runner, inputFile, run) == StageOutcome::Error) {
            run.stopped = true; // ошибка стадии уже диагностирована
            break;
        }
    }
}

StageOutcome Pipeline::runReadParsePhase(SemanticPassRunner&, MapperFile inputFile, PhaseRun& run) {
    // Read source and register main file as a module.
    // parseSourceModule recursively parses the file (expand_module=true)
    // and stores the result in the registry.
    loadDslMacros();
    // Пакеты (.trust) извлекаются в build/temp-каталог (не рядом с архивом),
    // чтобы исходники пакета не оседали в дереве исходников пакета.
    loader().setPackageCacheDir(computeBuildDir(m_opts) / std::string(utils::kPackagesSubdir));
    // Scope root: явный --module-root или каталог входного файла; пути модулей/пакетов — из CLI.
    std::filesystem::path moduleRoot =
        m_opts.module_root.empty() ? std::filesystem::path(m_opts.input_file).parent_path() : std::filesystem::path(m_opts.module_root);
    if (moduleRoot.empty()) {
        moduleRoot = std::filesystem::current_path();
    }
    std::error_code root_ec;
    const std::filesystem::path canonicalRoot = std::filesystem::weakly_canonical(moduleRoot, root_ec);
    if (!root_ec) {
        moduleRoot = canonicalRoot;
    }
    std::vector<std::filesystem::path> modulePaths;
    modulePaths.reserve(m_opts.module_paths.size() + 1);
    for (const std::string& path : m_opts.module_paths) {
        modulePaths.emplace_back(path);
    }
    // `--stdlib` (use_stdlib) добавляет корень распакованного stdlib к путям ПОИСКА модулей: модули
    // адресуются без пакетного префикса (`\std();`, `\\builtin\string();`); `--no-stdlib` корень
    // убирает. Источник — верифицированный кэш; при его недоступности — распаковка в build-каталог.
    if (m_opts.use_stdlib) {
        const StdlibCacheResult cache = ensureStdlibCacheEntry();
        if (cache.status == StdlibCacheStatus::kHit) {
            modulePaths.push_back(cache.entry);
            loader().setStdlibRoot(cache.entry);
        } else {
            const std::optional<std::filesystem::path> archive = locateResourcePackage("stdlib");
            if (!archive) {
                m_ctx.diag().reportError(pipeline::ErrorId::StdlibUnavailable, MapperRange{},
                                         cache.error.empty() ? "standard library package 'stdlib.trust' is not available in the toolchain resource directory"
                                                             : cache.error);
                return StageOutcome::Error;
            }
            const std::filesystem::path fallback = computeBuildDir(m_opts) / "stdlib-modules";
            std::error_code clean_ec;
            std::filesystem::remove_all(fallback, clean_ec);
            std::string extract_error;
            if (!extractAndVerifyPackage(*archive, fallback, extract_error)) {
                std::string reason = extract_error;
                if (!cache.error.empty()) {
                    reason += " (cache: " + cache.error + ")";
                }
                m_ctx.diag().reportError(pipeline::ErrorId::StdlibUnavailable, MapperRange{}, reason);
                return StageOutcome::Error;
            }
            modulePaths.push_back(fallback);
            loader().setStdlibRoot(fallback);
        }
    }
    loader().setModuleSearchPaths(std::move(modulePaths));
    std::vector<std::filesystem::path> packagePaths;
    packagePaths.reserve(m_opts.package_paths.size());
    for (const std::string& path : m_opts.package_paths) {
        packagePaths.emplace_back(path);
    }
    loader().setPackageSearchPaths(std::move(packagePaths));
    if (run.req.mode == RunMode::kProgram) {
        // Главный файл программы - от него отсчитывается имя модуля (@_MODULE_NAME_)
        // и имя entry-функции. Должен быть установлен до парсинга (parseSourceModule).
        m_ctx.source().setMainModuleFile(inputFile);
    }
    const std::string moduleName = std::string(m_ctx.source().filename(inputFile));
    // Идентичность модуля — канонический путь файла (как у импортируемых модулей); source-map
    // имя относительно baseDirectory оставляем только как display-имя корневого ModuleNode.
    std::error_code input_path_ec;
    std::filesystem::path canonicalInput = std::filesystem::weakly_canonical(std::filesystem::path(m_opts.input_file), input_path_ec);
    if (input_path_ec) {
        canonicalInput = std::filesystem::absolute(std::filesystem::path(m_opts.input_file), input_path_ec);
    }
    const std::string moduleId = input_path_ec ? std::string(m_opts.input_file) : canonicalInput.generic_string();
    std::filesystem::path inputDir = std::filesystem::path(m_opts.input_file).parent_path();
    if (inputDir.empty()) {
        inputDir = std::filesystem::current_path();
    }
    std::error_code input_ec;
    const std::filesystem::path canonicalInputDir = std::filesystem::weakly_canonical(inputDir, input_ec);
    if (!input_ec) {
        inputDir = canonicalInputDir;
    }
    const bool rootProgram = (inputDir == moduleRoot);
    const bool allowNoHeader = rootProgram;
    const ModuleIndex idx = loader().parseSourceModule(moduleId, inputFile, {}, moduleRoot, {}, allowNoHeader);
    run.result.mainModuleIndex = idx; // главный модуль — всегда модуль входного файла
    m_current_module = idx;           // ICE-контекст: модуль, который компилируется

    // Идентичность объявлений ([identity.declaration-determinism]) для ВСЕХ загруженных модулей (главный + импорты) ДО семантики:
    // форма record хранит `DeclId` поля как ключ связи «член AST ↔ поле формы» ([fact.no-ordinal-coupling]). Идемпотентно.
    for (std::size_t i = 0; i < loader().moduleCount(); ++i) {
        const ModuleIndex midx{i};
        if (loader().isLoaded(midx)) {
            assignDeclarationIds(loader().bodyAst(midx), loader().moduleLogicalName(midx), &m_ctx.declCppFacts(), &m_ctx.declNodes());
        }
    }

    // Root node of the program is a ModuleNode wrapping the module body.
    // Тело каждого загруженного модуля уже сконвертировано ОДИН раз загрузчиком
    // (сразу после парсинга), поэтому здесь конверсии нет.
    std::vector<AstNodePtr> astNodes = buildModuleRoot(idx);
    run.result.astNodes = std::move(astNodes);
    if (run.req.mode == RunMode::kProgram) {
        // Заполнить экспорт-интерфейс сайтов импорта (анализатор).
        resolveImportExports(m_ctx, loader(), *run.result.astNodes);
    } else {
        // Контроль «признака обработки» атрибутов сразу после конвертации Term->AST
        // (severity -Wunhandled-attr). В программном режиме отчёт идёт после
        // кодогенерации; в аналитическом без неё это единственная точка.
        reportUnhandledAttributes(m_ctx, *run.result.astNodes);
    }
    return StageOutcome::Done;
}

StageOutcome Pipeline::runSemanticPhase(SemanticPassRunner& runner, MapperFile inputFile, PhaseRun& run) {
    if (!hasStep(run.req.steps, FrontendSteps::Semantic)) {
        return StageOutcome::NoWork; // ParseAST-only прогон (--emit-module-deps, emit-режимы)
    }
    // При errorCount>0 после ParseAST semantic/transpile НЕ запускаются (AST — восстановленный
    // префикс после parser error recovery, а не только обрезанный). LSP-recover
    // (allow_semantic_on_errors) допускает частичный AST.
    if (hasStep(run.req.steps, FrontendSteps::ParseAST) && m_ctx.diag().errorCount() > 0 && !m_opts.allow_semantic_on_errors) {
        run.stopped = true;
        return StageOutcome::Done;
    }
    EXPECT(run.result.astNodes.has_value() && "runAst must produce astNodes");
    // Вход семантики — узлы программы (реализации stdlib приходят явными импортами модулей).
    run.semanticOk = runner.run(*run.result.astNodes);
    // Provider-гейт: реализации builtin-типов нужны ТОЛЬКО C++-кодогену. Прогон без C++-бэкенда
    // (semantic-only, SMT/контракты, LSP) работает с интерфейсами и реализаций не требует.
    if (run.semanticOk && run.req.cpp && !verifySemanticProviders(m_ctx, *run.result.astNodes)) {
        run.semanticOk = false;
    }
    // Семантическая модель — продукт фазы, а не LSP-опция: таблица символов (persistent),
    // видимость импорта и ссылки собираются всегда, в т.ч. на частичном AST после ошибок.
    // Макросы дособираются до передачи контекста анализа в модель (дальше она неизменяема).
    appendMacroSymbols(m_ctx, runner.symbolIndex());
    ModuleProjection modules;
    modules.mainModuleIndex = run.result.mainModuleIndex;
    modules.moduleNames.reserve(loader().moduleCount());
    for (std::size_t i = 0; i < loader().moduleCount(); ++i) {
        modules.moduleNames.emplace_back(loader().moduleLogicalName(ModuleIndex{i}));
    }
    // Ссылки имя→объявление текущего файла (переход/hover по ссылке):
    // один обход AST по материализованным семантикой фактам.
    ReferenceIndex references;
    const ModuleTargetRangeOf moduleTargetRangeOf = [this](ModuleIndex index) -> MapperRange {
        const std::string_view modulePath = loader().modulePath(index);
        const MapperFile file = m_ctx.source().findFileIdx(std::string(modulePath));
        if (file.isInvalid()) {
            return {};
        }
        const MapperLocation loc = m_ctx.source().makeLoc(file, 1);
        return m_ctx.source().makeRange(loc, loc);
    };
    const NamespaceTypeTargetRangeOf namespaceTypeTargetRangeOf = [this](std::string_view parent, std::string_view name) -> MapperRange {
        const std::string qualified = parent.empty() ? std::string(name) : std::string(parent) + "::" + std::string(name);
        for (std::size_t i = 0; i < loader().moduleCount(); ++i) {
            const ModuleIndex module{i};
            if (!loader().isLoaded(module) || !loader().hasInterfaceFacts(module)) {
                continue;
            }
            for (const ExportEntry& entry : loader().exportEntries(module)) {
                if (entry.qualifiedName != qualified || !entry.node) {
                    continue;
                }
                const ParserToken::Kind kind = entry.node->kind();
                if (kind == ParserToken::Kind::TypeDecl || kind == ParserToken::Kind::ClassDecl || kind == ParserToken::Kind::StructDecl ||
                    kind == ParserToken::Kind::EnumDecl) {
                    return entry.node->range();
                }
            }
        }
        return {};
    };
    for (const AstNodePtr& root : *run.result.astNodes) {
        if (root != nullptr) {
            collectReferences(*root, inputFile, m_ctx.types(), m_ctx.source(), references, moduleTargetRangeOf, namespaceTypeTargetRangeOf, &m_ctx.declNodes());
        }
    }
    run.result.semantics.emplace(runner.takeAnalysis(), m_ctx.stringsPool(), m_types, std::move(modules), std::move(references));
    return StageOutcome::Done;
}

std::optional<HirModule> Pipeline::buildLoweredHir(const std::vector<AstNodePtr>& roots, bool verify) {
    // HIR — производная форма (глубокий клон AST + lowering): единственный структурный вход
    // бэкендов и flow-анализов. Строится ПОСЛЕ семантики и из неизменённой AST.
    HirModule hir = buildHir(roots, m_ctx, *m_types);
    // Гейт контракта J2: структурная корректность и полнота материализованных фактов
    // проверяются ДО потребителей (flow-анализы/кодоген). Нарушение — ICE-политика.
    if (verify) {
        if (const auto violation = verifyHir(hir)) {
            reportInternalError(m_ctx.diag(), m_opts.allow_semantic_on_errors, *violation);
            // Потребители HIR не запускаются на непроверенном представлении: гейт errorCount
            // остановит конвейер (Finalize) до установки hirNodes.
            return std::nullopt;
        }
    }
    return hir;
}

StageOutcome Pipeline::runLowerHirPhase(SemanticPassRunner& runner, MapperFile, PhaseRun& run) {
    if (!hasStep(run.req.steps, FrontendSteps::Semantic)) {
        return StageOutcome::NoWork; // ParseAST-only прогон: HIR не строится
    }
    // После ICE представление недостоверно - HIR не строим.
    if (runner.crashed()) {
        run.hir.reset();
        return StageOutcome::NoWork;
    }
    run.hir = buildLoweredHir(*run.result.astNodes, run.semanticOk);
    return StageOutcome::Done;
}

StageOutcome Pipeline::runOptimizePhase(SemanticPassRunner&, MapperFile, PhaseRun& run) {
    // A/B cross-check (ARCHITECTURE §6, [safety.observability]): без стадии артефакт строится на языковых типах
    // (`trust::Any` для untyped-параметров) — тот же путь, что уже используется модульными
    // артефактами и заголовками. Стадия не строит факт, бэкенды получают `nullptr`.
    if (!m_opts.arg_type_derive) {
        return StageOutcome::NoWork;
    }
    // Ошибочный прогон (parser/semantic ERROR): представление недостоверно — факт не строится,
    // бэкенды не запускаются (Finalize выставляет `stopped`). Останавливающий гейт — не эта фаза.
    // `semanticOk=false` — частичная семантика (recover/LSP): типы недостоверны, вывод не делаем.
    // `errorCount>0` — прогон с диагностированными ошибками (в т.ч. обычными Error): Optimize не
    // работает на недостоверном представлении, даже если `semanticOk` не был сброшен.
    if (!run.hir || !run.mir || !run.result.semantics || !run.semanticOk || m_ctx.diag().errorCount() > 0) {
        return StageOutcome::NoWork;
    }
    // Валидный прогон обязан иметь hotness: FlowAnalyses идёт до Optimize и не пропускается при
    // достоверном MIR. Отсутствие — нарушение порядка фаз ([pipeline.declarative]), а не «нечего делать».
    EXPECT(run.hotness.has_value() && "Optimize requires hotness: FlowAnalyses must precede it on a valid run");
    // Публикуемые заголовком объявления: главный юнит этой сборки — ПРОГРАММА; заголовок для него
    // не эмитится, а импортируемые модули компилируются отдельными (fact-free) юнитами. Поэтому
    // множество публикаций пусто: правило «интерфейс — без факта» обеспечивается тем, что таблица
    // передаётся только программному юниту. Точка расширения (будущая header-only-сборка главного
    // модуля) — заполнить set из `loader().interfaceFacts(mainModuleIndex)`.
    const std::set<DeclId>* publishedDecls = nullptr;
    // Фаза только ВЫЗЫВАЕТ стадию ([pipeline.declarative]): логика анализа принадлежит компоненту `optimize`
    // (`optimize::buildRepresentations`), а не оркестратору. Сигнатура функции читается у владельца
    // (`semantic`), реестр типов — единственная точка интернирования набора (T2). Факт представления —
    // данные стадии, публикует `Finalize`; бэкенды читают его через аксессор `representationOf` ([backend.no-reanalysis]).
    run.representations = optimize::buildRepresentations(optimize::OptimizeInputs{.hir = *run.hir,
                                                                                  .semantics = *run.result.semantics,
                                                                                  .closures = *m_types,
                                                                                  .attrs = m_ctx.attrs(),
                                                                                  .hotness = *run.hotness,
                                                                                  .diag = m_ctx.diag(),
                                                                                  .options = m_ctx.opts(),
                                                                                  .publishedDecls = publishedDecls});
    return StageOutcome::Done;
}

StageOutcome Pipeline::runBuildMirPhase(SemanticPassRunner&, MapperFile, PhaseRun& run) {
    if (!run.hir) {
        return StageOutcome::NoWork;
    }
    // MIR — единственный вход flow-анализов и верификатора: CFG строятся ОДИН раз (buildMir).
    flow::MirModule mir = flow::buildMir(run.hir->nodes(), m_ctx.attrs());
    if (run.semanticOk) {
        if (const auto violation = flow::verifyFlowModule(mir)) {
            reportInternalError(m_ctx.diag(), m_opts.allow_semantic_on_errors, *violation);
            // MIR не устанавливаем: FlowAnalyses получит NoWork, потребители не запускаются
            // на недостоверном представлении.
            return StageOutcome::Done;
        }
    }
    run.mir = std::move(mir);
    return StageOutcome::Done;
}

StageOutcome Pipeline::runFlowAnalysesPhase(SemanticPassRunner&, MapperFile, PhaseRun& run) {
    if (!run.mir) {
        return StageOutcome::NoWork;
    }
    // Анализы запускаются менеджером в порядке зависимостей (DA → borrow).
    flow::AnalysisManager manager;
    manager.add(std::make_unique<semantic::DefiniteAssignmentPass>(m_ctx));
    manager.add(std::make_unique<semantic::DependentFlowPass>(m_ctx));
    manager.run(*run.mir);
    // Read-model горячести (A: статическая частота по CFG/циклам; B: подсказки `@[hot@]`/`@[cold@]`).
    // Потребитель — `Optimize` (cost-model специализации); факт не хранится между прогонами.
    run.hotness = flow::computeHotness(*run.mir, m_ctx.attrs(), run.hir->nodes());
    return StageOutcome::Done;
}

StageOutcome Pipeline::runFinalizePhase(SemanticPassRunner&, MapperFile, PhaseRun& run) {
    if (!hasStep(run.req.steps, FrontendSteps::Semantic)) {
        return StageOutcome::NoWork;
    }
    if (!run.semanticOk) {
        run.stopped = true; // блокирующие ошибки семантики — backends не запускаются
        return StageOutcome::Done;
    }
    // Экспортированный generic без определения в компиляции (declaration-only форма не
    // выражает шаблоны). Диагностика добавляет ошибки - error-gate ниже её учитывает.
    EXPECT(run.result.semantics.has_value() && "Finalize requires the semantic model");
    checkExportedGenericDeclarations(run.result.mainModuleIndex, *run.result.semantics);
    // Коллизии одноимённых определений разных модулей: C++-ABI модуль-независим -> диагностируем
    // раньше линкера (см. `checkCrossModuleCollisions`).
    checkCrossModuleCollisions(*run.result.semantics);
    // Flow-анализы и верификатор выполняются ДО Finalize, поэтому их ошибки (uninit,
    // borrow, ICE-политика) обязаны так же останавливать бэкенды, как и ошибки семантики.
    if (m_ctx.diag().errorCount() > 0) {
        run.stopped = true;
        return StageOutcome::Done;
    }
    EXPECT(run.hir.has_value() && "successful semantic run must produce HIR");
    run.result.hirNodes = std::move(*run.hir);
    run.result.mir = std::move(run.mir);
    run.result.representations = std::move(run.representations);
    return StageOutcome::Done;
}

StageOutcome Pipeline::runBackendsPhase(SemanticPassRunner&, MapperFile, PhaseRun& run) {
    const bool verify_requested = verify::verifyModeFromOptions(m_ctx.opts()).has_value();
    // Присутствие target-слота = запрос стадии (единая конвенция для всех бэкендов).
    if (!run.req.cpp && !run.req.llvm && !run.req.smt && !verify_requested && !m_opts.noop_backend) {
        return StageOutcome::NoWork;
    }
    // Режимы разрешаются ОДИН раз (единственная точка) и передаются стадиям данными. Host даёт
    // BASELINE (владелец общих флагов — `semantic`); C++-плагин дополняет своими в своей роли,
    // поэтому host НЕ зависит от наличия C++-плагина (сценарий «только SMT»).
    const analysis::BehavioralModes modes = semantic::behavioralModesFromOptions(m_ctx.opts());
    const backend::StageContext ctx{.hir = run.result.hirNodes ? &*run.result.hirNodes : nullptr,
                                    .mir = run.result.mir ? &*run.result.mir : nullptr,
                                    .modes = modes,
                                    .mainModuleIndex = run.result.mainModuleIndex};
    backend::BackendRequest back_req{.ctx = ctx, .cpp = run.req.cpp, .llvm = run.req.llvm, .smt = run.req.smt};
    if (verify_requested) {
        back_req.verify.emplace();
    }
    if (m_opts.noop_backend) {
        back_req.noop.emplace();
    }
    backend::BackendServices services{m_ctx.runServices(), m_opts, m_ctx.declCppFacts()};
    // Подготовка запросов стадий (данные семантики/путей/политики записи) — prepare-хуки строк таблицы.
    backend::StagePrepareContext prepare{
        .semantics = run.result.semantics ? &*run.result.semantics : nullptr,
        .loader = &loader(),
        .opts = &m_opts,
        .representations = run.result.representations ? &*run.result.representations : nullptr,
        .mainModuleIndex = run.result.mainModuleIndex,
        .programCppIndex = &m_program_cppt_idx,
    };
    backend::StageOutputs outputs;
    if (!backend::runBackendStages(backend::kBackendStages, m_registry, services, back_req, outputs, &prepare)) {
        return StageOutcome::Error; // ошибка стадии уже диагностирована
    }
    // Артефакты стадий публикует оркестратор: стадии не знают про агрегат прогона ([layer.owner-transfer]/[backend.no-reanalysis]).
    run.result.artifacts = std::move(outputs);
    return StageOutcome::Done;
}

} // namespace trust
