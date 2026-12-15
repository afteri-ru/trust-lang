// Реализации фаз декларативного конвейера (см. include/pipeline/run/phases.hpp).
// Единственный оркестратор — `Pipeline::runPhases` (таблица PIPELINE_PHASE_LIST без условий
// реализации); гейты остановки фронтенда владеют фазы, бэкенды — контракт `runBackendStages`.
#include "pipeline/pipeline.hpp"

#include "pipeline/backend/checks.hpp"
#include "pipeline/backend/stages.hpp"
#include "pipeline/dsl/dsl.hpp"
#include "pipeline/modules/artifacts.hpp"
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
#include "transpiler/transpiler.hpp"
#include "types/type_read.hpp"
#include "types/type_system.hpp"
#include "ast/declaration_ids.hpp"
#include "utils/build_record.hpp"
#include "utils/hash.hpp"
#include "utils/error.hpp"
#include "verify/verify.hpp"

#include <cstddef>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace trust {

analysis::BehavioralModes codegenBehavioralModes(const Options& opts) {
    return codegenModes(semantic::behavioralModesFromOptions(opts), opts);
}

void Pipeline::runPhases(SemanticPassRunner& runner, MapperFile inputFile, PhaseRun& run) {
    struct PhaseEntry {
        PhaseKind kind;
        backend::StageOutcome (Pipeline::*fn)(SemanticPassRunner&, MapperFile, PhaseRun&);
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
        if ((this->*entry.fn)(runner, inputFile, run) == backend::StageOutcome::Error) {
            run.stopped = true; // ошибка стадии уже диагностирована
            break;
        }
    }
}

backend::StageOutcome Pipeline::runReadParsePhase(SemanticPassRunner&, MapperFile inputFile, PhaseRun& run) {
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
        std::string cache_error;
        if (const std::optional<std::filesystem::path> stdlib_root = ensureStdlibCacheEntry(cache_error)) {
            modulePaths.push_back(*stdlib_root);
            loader().setStdlibRoot(*stdlib_root);
        } else if (!cache_error.empty()) {
            FAULT("standard library package could not be extracted: {}", cache_error);
        } else {
            const std::optional<std::filesystem::path> archive = locateResourcePackage("stdlib");
            if (!archive) {
                FAULT("standard library package 'stdlib.trust' is not available in the toolchain resource directory");
            }
            const std::filesystem::path fallback = computeBuildDir(m_opts) / "stdlib-modules";
            std::error_code clean_ec;
            std::filesystem::remove_all(fallback, clean_ec);
            std::string extract_error;
            if (!extractAndVerifyPackage(*archive, fallback, extract_error)) {
                FAULT("standard library package could not be extracted: {}", extract_error);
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

    // Идентичность объявлений (R23) для ВСЕХ загруженных модулей (главный + импорты) ДО семантики:
    // форма record хранит `DeclId` поля как ключ связи «член AST ↔ поле формы» (R14). Идемпотентно.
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
        reportUnhandledAttributes(m_ctx.runServices(), *run.result.astNodes);
    }
    return backend::StageOutcome::Done;
}

backend::StageOutcome Pipeline::runSemanticPhase(SemanticPassRunner& runner, MapperFile inputFile, PhaseRun& run) {
    if (!hasStep(run.req.steps, FrontendSteps::Semantic)) {
        return backend::StageOutcome::NoWork; // ParseAST-only прогон (--emit-module-deps, emit-режимы)
    }
    // При errorCount>0 после ParseAST semantic/transpile НЕ запускаются (AST — восстановленный
    // префикс после parser error recovery, а не только обрезанный). LSP-recover
    // (allow_semantic_on_errors) допускает частичный AST.
    if (hasStep(run.req.steps, FrontendSteps::ParseAST) && m_ctx.diag().errorCount() > 0 && !m_opts.allow_semantic_on_errors) {
        run.stopped = true;
        return backend::StageOutcome::Done;
    }
    EXPECT(run.result.astNodes.has_value() && "runAst must produce astNodes");
    // Вход семантики — узлы программы (реализации stdlib приходят явными импортами модулей).
    run.semanticOk = runner.run(*run.result.astNodes);
    // Provider-гейт: реализации builtin-типов нужны ТОЛЬКО C++-кодогену. Прогон без C++-бэкенда
    // (semantic-only, SMT/контракты, LSP) работает с интерфейсами и реализаций не требует.
    if (run.semanticOk && run.req.cpp && !verifySemanticProviders(m_ctx, *run.result.astNodes)) {
        run.semanticOk = false;
    }
    // Операнды возбуждения (`%| x |%`) доступны только на типизированной AST (после семантики, до HIR):
    // проверяем, что брошенный класс — исключение, и что неименованная передача несёт значение.
    if (run.semanticOk) {
        reportThrowNotException(m_ctx.runServices(), *run.result.astNodes);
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
    for (const AstNodePtr& root : *run.result.astNodes) {
        if (root != nullptr) {
            collectReferences(*root, inputFile, m_ctx.types(), m_ctx.source(), references);
        }
    }
    run.result.semantics.emplace(runner.takeAnalysis(), m_ctx.stringsPool(), m_types, std::move(modules), std::move(references));
    return backend::StageOutcome::Done;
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

backend::StageOutcome Pipeline::runLowerHirPhase(SemanticPassRunner& runner, MapperFile, PhaseRun& run) {
    if (!hasStep(run.req.steps, FrontendSteps::Semantic)) {
        return backend::StageOutcome::NoWork; // ParseAST-only прогон: HIR не строится
    }
    // После ICE представление недостоверно - HIR не строим.
    if (runner.crashed()) {
        run.hir.reset();
        return backend::StageOutcome::NoWork;
    }
    run.hir = buildLoweredHir(*run.result.astNodes, run.semanticOk);
    return backend::StageOutcome::Done;
}

backend::StageOutcome Pipeline::runOptimizePhase(SemanticPassRunner&, MapperFile, PhaseRun& run) {
    // A/B cross-check (ARCHITECTURE §6, R52): без стадии артефакт строится на языковых типах
    // (`trust::Any` для untyped-параметров) — тот же путь, что уже используется модульными
    // артефактами и заголовками. Стадия не строит факт, бэкенды получают `nullptr`.
    if (!m_opts.arg_type_derive) {
        return backend::StageOutcome::NoWork;
    }
    // Ошибочный прогон (parser/semantic ERROR): представление недостоверно — факт не строится,
    // бэкенды не запускаются (Finalize выставляет `stopped`). Останавливающий гейт — не эта фаза.
    // `semanticOk=false` — частичная семантика (recover/LSP): типы недостоверны, вывод не делаем.
    // `errorCount>0` — прогон с диагностированными ошибками (в т.ч. обычными Error): Optimize не
    // работает на недостоверном представлении, даже если `semanticOk` не был сброшен.
    if (!run.hir || !run.mir || !run.result.semantics || !run.semanticOk || m_ctx.diag().errorCount() > 0) {
        return backend::StageOutcome::NoWork;
    }
    // Валидный прогон обязан иметь hotness: FlowAnalyses идёт до Optimize и не пропускается при
    // достоверном MIR. Отсутствие — нарушение порядка фаз (R19), а не «нечего делать».
    EXPECT(run.hotness.has_value() && "Optimize requires hotness: FlowAnalyses must precede it on a valid run");
    // Публикуемые заголовком объявления: главный юнит этой сборки — ПРОГРАММА; заголовок для него
    // не эмитится, а импортируемые модули компилируются отдельными (fact-free) юнитами. Поэтому
    // множество публикаций пусто: правило «интерфейс — без факта» обеспечивается тем, что таблица
    // передаётся только программному юниту. Точка расширения (будущая header-only-сборка главного
    // модуля) — заполнить set из `loader().interfaceFacts(mainModuleIndex)`.
    const std::set<DeclId>* publishedDecls = nullptr;
    // Фаза только ВЫЗЫВАЕТ стадию (R19): логика анализа принадлежит компоненту `optimize`
    // (`optimize::buildRepresentations`), а не оркестратору. Сигнатура функции читается у владельца
    // (`semantic`), реестр типов — единственная точка интернирования набора (T2). Факт представления —
    // данные стадии, публикует `Finalize`; бэкенды читают его через аксессор `representationOf` (R39).
    run.representations = optimize::buildRepresentations(optimize::OptimizeInputs{.hir = *run.hir,
                                                                                  .semantics = *run.result.semantics,
                                                                                  .closures = *m_types,
                                                                                  .attrs = m_ctx.attrs(),
                                                                                  .hotness = *run.hotness,
                                                                                  .diag = m_ctx.diag(),
                                                                                  .options = m_ctx.opts(),
                                                                                  .publishedDecls = publishedDecls});
    return backend::StageOutcome::Done;
}

backend::StageOutcome Pipeline::runBuildMirPhase(SemanticPassRunner&, MapperFile, PhaseRun& run) {
    if (!run.hir) {
        return backend::StageOutcome::NoWork;
    }
    // MIR — единственный вход flow-анализов и верификатора: CFG строятся ОДИН раз (buildMir).
    flow::MirModule mir = flow::buildMir(run.hir->nodes(), m_ctx.attrs());
    if (run.semanticOk) {
        if (const auto violation = flow::verifyFlowModule(mir)) {
            reportInternalError(m_ctx.diag(), m_opts.allow_semantic_on_errors, *violation);
            // MIR не устанавливаем: FlowAnalyses получит NoWork, потребители не запускаются
            // на недостоверном представлении.
            return backend::StageOutcome::Done;
        }
    }
    run.mir = std::move(mir);
    return backend::StageOutcome::Done;
}

backend::StageOutcome Pipeline::runFlowAnalysesPhase(SemanticPassRunner&, MapperFile, PhaseRun& run) {
    if (!run.mir) {
        return backend::StageOutcome::NoWork;
    }
    // Анализы запускаются менеджером в порядке зависимостей (DA → borrow).
    flow::AnalysisManager manager;
    manager.add(std::make_unique<semantic::DefiniteAssignmentPass>(m_ctx));
    manager.add(std::make_unique<semantic::DependentFlowPass>(m_ctx));
    manager.run(*run.mir);
    // Read-model горячести (A: статическая частота по CFG/циклам; B: подсказки `@[hot]`/`@[cold]`).
    // Потребитель — `Optimize` (cost-model специализации); факт не хранится между прогонами.
    run.hotness = flow::computeHotness(*run.mir, m_ctx.attrs(), run.hir->nodes());
    return backend::StageOutcome::Done;
}

backend::StageOutcome Pipeline::runFinalizePhase(SemanticPassRunner&, MapperFile, PhaseRun& run) {
    if (!hasStep(run.req.steps, FrontendSteps::Semantic)) {
        return backend::StageOutcome::NoWork;
    }
    if (!run.semanticOk) {
        run.stopped = true; // блокирующие ошибки семантики — backends не запускаются
        return backend::StageOutcome::Done;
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
        return backend::StageOutcome::Done;
    }
    EXPECT(run.hir.has_value() && "successful semantic run must produce HIR");
    run.result.hirNodes = std::move(*run.hir);
    run.result.mir = std::move(run.mir);
    run.result.representations = std::move(run.representations);
    return backend::StageOutcome::Done;
}

backend::StageOutcome Pipeline::runBackendsPhase(SemanticPassRunner&, MapperFile, PhaseRun& run) {
    const bool verify_requested = verify::verifyModeFromOptions(m_ctx.opts()).has_value();
    // Присутствие target-слота = запрос стадии (единая конвенция для всех бэкендов).
    if (!run.req.cpp && !run.req.llvm && !run.req.smt && !verify_requested && !m_opts.noop_backend) {
        return backend::StageOutcome::NoWork;
    }
    // Режимы разрешаются ОДИН раз (единственная точка) и передаются стадиям данными.
    const analysis::BehavioralModes modes = codegenBehavioralModes(m_ctx.opts());
    backend::BackendRequest back_req{.hir = run.result.hirNodes ? &*run.result.hirNodes : nullptr,
                                     .mir = run.result.mir ? &*run.result.mir : nullptr,
                                     .modes = modes,
                                     .mainModuleIndex = run.result.mainModuleIndex,
                                     .cpp = run.req.cpp,
                                     .llvm = run.req.llvm,
                                     .smt = run.req.smt};
    // Целевой контракт — данные стадии (R37/E20): невладеющая ссылка на per-run владельца значений.
    back_req.target = &m_ctx.target();
    // Факт представления (владелец — стадия `Optimize`) — данные стадии (R39): бэкенды читают его
    // через аксессор `representationOf`, не пересчитывая.
    back_req.representations = run.result.representations ? &*run.result.representations : nullptr;
    if (m_opts.noop_backend) {
        back_req.noop.emplace();
    }
    // Гейт доказательств: режим — данные стадии; сертификат пишется рядом с входом.
    if (verify_requested) {
        backend::VerifyTarget verify_target;
        if (!m_opts.input_file.empty()) {
            // Сертификат — артефакт сборки: <build_dir>/<stem>.trustcert (тот же каталог, что .cppt).
            const std::filesystem::path build_dir = computeBuildDir(m_opts);
            std::filesystem::path cert = build_dir / std::filesystem::path(m_opts.input_file).stem();
            cert += ".trustcert";
            verify_target.certificatePath = cert;
            const auto inputHash = utils::md5HexFile(m_opts.input_file);
            if (!inputHash.has_value()) {
                FAULT("certificate input hash requires a readable input file: {}", m_opts.input_file);
            }
            verify_target.inputHash = *inputHash;
        }
        back_req.verify = std::move(verify_target);
    }
    backend::BackendServices services{m_ctx.runServices(), m_opts, loader()};
    // Классификатор заголовков ПАКЕТОВ (program `<stem>.hppt` / stdlib `stdlib.hppt`): сайты
    // импортов включают заголовок ТОЛЬКО кросс-пакетный (один TU на пакет).
    const std::filesystem::path build_dir = computeBuildDir(m_opts);
    const std::filesystem::path program_header_path = rootModuleHeaderPath(build_dir, loader().moduleLogicalName(run.result.mainModuleIndex));
    const std::string program_header_name = program_header_path.filename().string();
    const std::string stdlib_header_name = computeStdlibHpptPath(m_opts).filename().string();
    const std::function<std::string(ModuleIndex)> package_header_of = [&](ModuleIndex owner) -> std::string {
        return loader().isStdlibModule(owner) ? stdlib_header_name : program_header_name;
    };
    // Главный TU пакета программы: индекс output-записи (для дописывания тел пользовательских
    // модулей) и интерфейсная проекция главного модуля (пакетный заголовок + пропуск публикуемых
    // объявлений в `.cppt`). Заголовок пакета эмитит `generateModuleOutputs`; здесь нужна только
    // проекция (published decls) — она выводится из фактов интерфейса, не из эмиссии.
    backend::HeaderArtifact main_header;
    if (back_req.cpp.has_value()) {
        m_program_cppt_idx = back_req.cpp->index;
        // Главный TU пакета — единица АГРЕГАЦИИ только при НЕСКОЛЬКИХ модулях пакета: тогда он
        // включает пакетный заголовок и пропускает публикуемые объявления. Одно-модульный пакет —
        // САМОДОСТАТОЧНЫЙ TU (без `#include` заголовка, объявления мапятся в `.cppt`). То же правило
        // применяет `generateModuleOutputs` (`programPackageIsMultiModule`).
        if (run.result.semantics.has_value()) {
            // Forward-объявления обязаны использовать экспортное C++-имя своего определения и в
            // ОДНОстраничном `.cppt` (там `projectModuleHeader` не вызывается) — иначе undefined symbol.
            propagateForwardExportNames(back_req.mainModuleIndex, *run.result.semantics);
        }
        if (run.result.semantics.has_value() && programPackageIsMultiModule(loader(), m_opts, back_req.mainModuleIndex)) {
            ModuleHeaderProjection projection = projectModuleHeader(back_req.mainModuleIndex, *run.result.semantics, package_header_of);
            main_header.path = program_header_path;
            main_header.publishedDeclarations = std::move(projection.publishedDeclarations);
            main_header.headerDeclIds = std::move(projection.headerDeclIds);
            back_req.mainHeader = &main_header;
        }
    }
    back_req.packageHeaderOf = &package_header_of;
    backend::StageOutputs outputs;
    if (!backend::runBackendStages(backend::kBackendStages, services, back_req, outputs)) {
        return backend::StageOutcome::Error; // ошибка стадии уже диагностирована
    }
    // Артефакты стадий публикует оркестратор: стадии не знают про агрегат прогона (R12/R39).
    run.result.cpp = std::move(outputs.cpp);
    run.result.llvm = std::move(outputs.llvm);
    run.result.smt = std::move(outputs.smt);
    return backend::StageOutcome::Done;
}

} // namespace trust
