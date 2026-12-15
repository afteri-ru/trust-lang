#include "pipeline/modules/diag.hpp"

// Модульные единицы трансляции: корневой узел, прогон модуля, выводы и файлы.
#include "pipeline/pipeline.hpp"
#include "ast/declaration_ids.hpp"
#include "ast/definitions.hpp"
#include "diag/diag.hpp"
#include "pipeline/backend/stages.hpp"
#include "pipeline/modules/artifacts.hpp"
#include "pipeline/paths/paths.hpp"
#include "pipeline/run/run.hpp"
#include "pipeline/sourcemap/source_map.hpp"
#include "driver/codegen_args.hpp"
#include "ast/ast_nodes.hpp"
#include "ir/hir_module.hpp"
#include "module_loader/import_exports.hpp"
#include "module_loader/module_export.hpp"
#include "module_loader/module_loader.hpp"
#include "semantic/analysis_api.hpp"
#include "session/context.hpp"
#include "syntax/term/term.h"
#include "transpiler/transpiler.hpp"
#include "types/type_read.hpp"
#include "types/types.hpp"
#include "utils/utils.hpp"
#include <algorithm>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>
namespace trust {

void Pipeline::checkExportedGenericDeclarations(ModuleIndex mainModuleIndex, const SemanticModel& semantics) {
    const auto sameOverload = [&semantics](const FuncDecl& a, const FuncDecl& b) { return semantics.canonicalDeclOf(a) == semantics.canonicalDeclOf(b); };
    for (std::size_t i = 0; i < loader().moduleCount(); ++i) {
        const ModuleIndex idx{i};
        if (idx == mainModuleIndex || !loader().isLoaded(idx)) {
            continue;
        }
        const ModuleInterfaceFacts& facts = loader().interfaceFacts(idx);
        for (const ExportEntry& entry : facts.entries) {
            if (!entry.node || !entry.node->is<FuncDecl>()) {
                continue;
            }
            const FuncDecl& fn = *entry.node->as<FuncDecl>();
            const bool generic = fn.m_templateParams.has_value() && !fn.m_templateParams->empty();
            if (!generic || fn.hasBody()) {
                continue;
            }
            // Native-импорты (`:= %cpp ...`) не эмитят C++-функцию: тела не требуется.
            if (fn.isNativeImport()) {
                continue;
            }
            // H-модель: определение обязано быть в ЭТОМ ЖЕ модуле, иначе заголовок невыразим.
            const AstNodePtr definition = facts.findFunctionDefinition(entry.qualifiedName, fn, sameOverload);
            if (definition) {
                continue;
            }
            m_ctx.diag().reportError(pipeline::ErrorId::ExportedGeneric, fn.range(), entry.qualifiedName);
        }
    }
}

namespace {

/// Определение функции, требующее проверки коллизий (тело, не alias/native).
bool isCollisionRelevantFunction(const AstNodePtr& node) {
    if (!node || !node->is<FuncDecl>()) {
        return false;
    }
    const auto& fn = *node->as<FuncDecl>();
    return definesEntity(fn) && fn.aliasKind() == AliasKind::None && !fn.bindsNativeCpp();
}

/// Тип, объявляемый узлом-объявлением типа (`Name ::= ...` / `Name ::- ...`): левое имя несёт
/// материализованный семантикой `resolvedTypeId`. INVALID — не TypeDecl либо имя не разрешено.
TypeId declaredTypeOfTypeDecl(const AstNodeBase& node) {
    const auto* binary = node.is<Binary>() ? node.as<Binary>() : nullptr;
    if (binary == nullptr || binary->m_left == nullptr || !binary->m_left->is<IdentName>()) {
        return INVALID_TYPE_ID;
    }
    return binary->m_left->as<IdentName>()->resolvedTypeId;
}

/// Транзитивно добавить тип и его type-детей в `used`. true — если добавлен хотя бы один НОВЫЙ тип.
bool addTypeClosure(const TypeReadModel& types, TypeId id, std::set<TypeId>& used) {
    if (id == INVALID_TYPE_ID) {
        return false;
    }
    const TypeId canonical = types.store().desugaredTypeId(id);
    if (canonical == INVALID_TYPE_ID || !used.insert(canonical).second) {
        return false;
    }
    if (const auto data = types.store().getTypeData(canonical); data.has_value()) {
        forEachTypeChild(*data, [&](TypeId child) { addTypeClosure(types, child, used); });
    }
    return true;
}

/// Провайдер-гейт на уровне ВКЛЮЧЕНИЯ (R1/R37): подавить объявления типов stdlib-модулей, которые
/// НЕ используются программой. Алгоритм — неподвижная точка: тип stdlib-объявления «нужен», если
/// он в `used` (использованные программой типы + замыкание по type-детям); нужный тип добавляет
/// своих type-детей, что может «оживить» другие объявления. Подавление — EAGER только для stdlib
/// (пакет program публикует ВСЕ свои типы). Возвращает DeclId подавляемых объявлений.
std::set<DeclId> computeSuppressedStdlibDecls(ModuleLoader& loader, const TypeReadModel& types, std::set<TypeId> used) {
    struct Entry {
        TypeId declared;
        DeclId id;
    };
    std::vector<Entry> entries;
    for (std::size_t i = 0; i < loader.moduleCount(); ++i) {
        const ModuleIndex idx{i};
        if (!loader.isLoaded(idx) || !loader.isStdlibModule(idx)) {
            continue;
        }
        for (const ExportEntry& entry : loader.interfaceFacts(idx).entries) {
            if (!entry.node || entry.node->kind() != ParserToken::Kind::TypeDecl) {
                continue;
            }
            const TypeId declared = declaredTypeOfTypeDecl(*entry.node);
            if (declared == INVALID_TYPE_ID) {
                continue;
            }
            const DeclId id = declarationIdOf(*entry.node);
            if (id.isValid()) {
                entries.push_back({declared, id});
            }
        }
    }
    std::set<DeclId> kept;
    bool changed = true;
    while (changed) {
        changed = false;
        for (const Entry& e : entries) {
            if (kept.count(e.id) != 0 || used.count(types.store().desugaredTypeId(e.declared)) == 0) {
                continue;
            }
            kept.insert(e.id);
            if (addTypeClosure(types, e.declared, used)) {
                changed = true;
            }
        }
    }
    std::set<DeclId> suppressed;
    for (const Entry& e : entries) {
        if (kept.count(e.id) == 0) {
            suppressed.insert(e.id);
        }
    }
    return suppressed;
}

} // namespace

void Pipeline::checkCrossModuleCollisions(const SemanticModel& semantics) {
    // Не-функции: ключ — qualified-имя (перегрузок нет).
    std::unordered_map<std::string, ModuleIndex> ownerOf;
    // Функции: коллизия — только при совпадении языковой перегрузки (одно имя + та же сигнатура).
    std::unordered_map<std::string, std::vector<std::pair<const FuncDecl*, ModuleIndex>>> functionDefs;
    const auto reportCollision = [&](const ExportEntry& entry, ModuleIndex first, ModuleIndex second) {
        m_ctx.diag().reportError(pipeline::ErrorId::ExportedName, entry.node->range(), entry.qualifiedName, loader().moduleLogicalName(first),
                                 loader().moduleLogicalName(second));
    };
    for (std::size_t i = 0; i < loader().moduleCount(); ++i) {
        const ModuleIndex idx{i};
        if (!loader().isLoaded(idx)) {
            continue;
        }
        for (const ExportEntry& entry : loader().interfaceFacts(idx).entries) {
            if (!entry.node) {
                continue;
            }
            // Владелец объявления, а не модуль-фасад: реэкспорт не должен считаться вторым определением.
            const ModuleIndex owner = entry.node->module.isValid() ? entry.node->module : idx;
            if (isCollisionRelevantFunction(entry.node)) {
                const auto& fn = *entry.node->as<FuncDecl>();
                auto& bucket = functionDefs[entry.qualifiedName];
                for (const auto& [previous, previousOwner] : bucket) {
                    if (previousOwner != owner && sameFunctionOverload(semantics, *previous, fn)) {
                        reportCollision(entry, previousOwner, owner);
                        break;
                    }
                }
                bucket.emplace_back(&fn, owner);
                continue;
            }
            std::optional<std::string> key;
            if (entry.node->is<VarDecl>()) {
                if (entry.node->as<VarDecl>()->m_initializer != nullptr) {
                    key = entry.qualifiedName;
                }
            } else if (entry.node->kind() == ParserToken::Kind::TypeDecl && isRecordTypeDecl(entry.node, /*wantBody=*/true)) {
                key = entry.qualifiedName;
            }
            if (!key.has_value()) {
                continue;
            }
            const auto [it, inserted] = ownerOf.emplace(*key, owner);
            if (inserted || it->second == owner) {
                continue;
            }
            reportCollision(entry, it->second, owner);
        }
    }
}

std::vector<AstNodePtr> Pipeline::buildModuleRoot(ModuleIndex idx) {
    // Root node of the module is a ModuleNode wrapping the module body. Тело модуля уже
    // сконвертировано загрузчиком (одна AST на модуль) - берём те же узлы.
    // Имя корня — ЛОГИЧЕСКАЯ идентичность модуля (заголовок/stem), НЕ путь ФС: путь зависит от
    // cwd и сделал бы dump/диагностики нестабильными (относительные каталоги запрещены).
    auto modTerm = Term::Create(TermID::MODULE, std::string(loader().moduleLogicalName(idx)));
    auto mn = std::make_shared<ModuleNode>(idx, std::move(modTerm));
    EXPECT(loader().isLoaded(idx) && "module body must be converted by the loader");
    mn->m_body = loader().bodyAst(idx);
    std::vector<AstNodePtr> roots;
    roots.push_back(std::move(mn));
    // Идентичность объявлений (R23): назначает владелец представления — детерминированно, в порядке
    // объявлений модуля-владельца (идемпотентно; порядок загрузки независимых модулей на id не влияет).
    assignDeclarationIds(roots, loader().moduleLogicalName(idx), &m_ctx.declCppFacts(), &m_ctx.declNodes());
    return roots;
}

Pipeline::ModuleUnitLowering Pipeline::lowerModuleUnit(ModuleIndex moduleIdx) {
    m_current_module = moduleIdx; // ICE-контекст: модуль, чей HIR строится
    ModuleUnitLowering unit;
    // Корневой узел модуля с полным телом (определения) - отдельная единица трансляции.
    unit.astNodes = buildModuleRoot(moduleIdx);
    resolveImportExports(m_ctx, loader(), unit.astNodes); // вложенные импорты внутри модуля

    if (m_ctx.diag().errorCount() > 0) {
        return unit;
    }
    // Семантика уже выполнена в главном юните над ТЕМИ ЖЕ (разделяемыми) узлами AST:
    // модульный юнит - codegen-проекция. Повторный semantic/flow-прогон не выполняется,
    // поэтому повторной регистрации типов/символов и дублей диагностик нет.
    // ЕДИНСТВЕННАЯ точка построения HIR — `buildLoweredHir` (та же, что у LowerHir-фазы).
    unit.hir = buildLoweredHir(unit.astNodes, /*verify=*/true);
    // Ошибки верификатора HIR тоже останавливают кодогенерацию (hir остаётся пустым).
    if (m_ctx.diag().errorCount() > 0) {
        return unit;
    }
    EXPECT(unit.hir.has_value() && "module unit must produce HIR from analyzed AST");
    return unit;
}

std::optional<PipelineResult> Pipeline::runCppToFile(MapperFile inputFile) {
    const std::filesystem::path cpptPath = computeCpptPath(m_opts);
    // Use the real .cppt basename so the source map's output filename can be
    // resolved back to the generated file (findFile / mappingAt).
    MapperFile outputIdx = m_ctx.source().addOutput(cpptPath.filename().string());
    if (outputIdx.isInvalid()) {
        m_ctx.diag().reportError(pipeline::ErrorId::OutputFile, MapperRange{}, cpptPath.filename().string());
        return std::nullopt;
    }

    RunRequest req;
    req.cpp = backend::CppTarget{outputIdx, cpptPath, /*deferSave=*/true};
    PipelineResult result = run(req, inputFile);
    if (!result.isValid() || m_ctx.diag().errorCount() > 0 || !result.cpp) {
        return std::nullopt;
    }
    return result;
}

std::optional<PipelineResult> Pipeline::runLlvmToFile(MapperFile inputFile) {
    const std::filesystem::path buildDir = computeBuildDir(m_opts);
    const std::filesystem::path stem = std::filesystem::path(m_opts.input_file).stem();
    const std::filesystem::path objectPath = buildDir / (stem.string() + ".o");
    std::error_code ec;
    std::filesystem::create_directories(objectPath.parent_path(), ec);
    if (ec) {
        m_ctx.diag().reportError(pipeline::ErrorId::OutputFile, MapperRange{}, objectPath.parent_path().string());
        return std::nullopt;
    }
    RunRequest req;
    req.llvm = backend::LlvmTarget{objectPath};
    PipelineResult result = run(req, inputFile);
    if (!result.isValid() || m_ctx.diag().errorCount() > 0 || !result.llvm) {
        return std::nullopt;
    }
    return result;
}

std::string Pipeline::moduleLogicalName(ModuleIndex idx) const {
    return std::string(loader().moduleLogicalName(idx));
}

Pipeline::ModuleOutputs Pipeline::generateModuleOutputs(ModuleIndex mainModuleIndex, const SemanticModel& semantics,
                                                        const representation::RepresentationTable* representations, const HirModule* mainHir) {
    ModuleOutputs out;
    const TypeReadModel readTypes = m_ctx.readTypes();
    // Один `.hppt` + один `.cppt` на ПАКЕТ компиляции: program (main + пользовательские модули) и
    // stdlib (stdlib-модули). Заголовок пакета — объединённые интерфейсы, `.cppt` — определения.
    // Главный TU пакета program уже эмитирован backend-стадией (`runCppToFile`, без записи) в
    // `m_program_cppt_idx`; здесь дописываются тела пользовательских модулей и запись одна.
    const std::filesystem::path buildDir = computeBuildDir(m_opts);
    const std::filesystem::path programCpptPath = computeCpptPath(m_opts);
    const std::filesystem::path programHeaderPath = rootModuleHeaderPath(buildDir, loader().moduleLogicalName(mainModuleIndex));
    const std::filesystem::path stdlibCpptPath = computeStdlibCpptPath(m_opts);
    const std::filesystem::path stdlibHeaderPath = computeStdlibHpptPath(m_opts);
    const std::string programHeaderName = programHeaderPath.filename().string();
    const std::string stdlibHeaderName = stdlibHeaderPath.filename().string();
    backend::BackendServices services{m_ctx.runServices(), m_opts, loader()};
    const analysis::BehavioralModes modes = codegenBehavioralModes(m_ctx.opts());
    const std::function<std::string(ModuleIndex)> packageHeaderOf = [&](ModuleIndex owner) -> std::string {
        return loader().isStdlibModule(owner) ? stdlibHeaderName : programHeaderName;
    };
    // Единое правило агрегации (см. runBackendsPhase): при ОДНО-модульном пакете главный TU —
    // самодостаточный (объявления мапятся в `.cppt`), поэтому заголовок main эмитится без маппинга;
    // при нескольких модулях заголовок несёт объявления (маппинг), а `.cppt` — только тела.
    const bool multiModuleProgram = programPackageIsMultiModule(loader(), m_opts, mainModuleIndex);

    // Порядок эмиссии модулей пакета — ОБРАТНЫЙ порядку загрузки (импортируемый модуль
    // регистрируется ПОСЛЕ импортёра, поэтому индекс растёт вдоль рёбер «импортёр → зависимость»):
    // зависимости эмитятся раньше зависимых, что делает агрегированный заголовок самодостаточным.
    const std::vector<ModuleArtifact> artifacts = moduleArtifactSet(loader(), m_opts, mainModuleIndex);
    std::vector<const ModuleArtifact*> programMods;
    std::vector<const ModuleArtifact*> stdlibMods;
    for (const ModuleArtifact& a : artifacts) {
        (a.isStdlib ? stdlibMods : programMods).push_back(&a);
    }
    const auto byDescIndex = [](const ModuleArtifact* a, const ModuleArtifact* b) { return a->index.value > b->index.value; };
    std::sort(programMods.begin(), programMods.end(), byDescIndex);
    std::sort(stdlibMods.begin(), stdlibMods.end(), byDescIndex);
    const auto fail = [&out]() {
        out.ok = false;
        return out;
    };

    // Типы, реально используемые пакетом program (замыкание по type-полям HIR): SEED гейта
    // публикации stdlib-объявлений. Собирается на програмном проходе ниже (main+пользовательские).
    std::set<TypeId> programUsedTypes;

    // --- Пакет program: заголовок (main + пользовательские модули) + тела user-модулей в главный TU ---
    std::optional<MapperFile> programHeaderIdx;
    bool programHeaderStarted = false;
    for (const ModuleArtifact* art : programMods) {
        // Главный модуль: используем HIR ПРОГОНА (тот же клон, что у кодогена `.cppt` и таблицы
        // представлений) — иначе агрегированный заголовок разошёлся бы с `.cppt` по C++-типам
        // специализированных параметров. Прочие модули пакета — свой lowering.
        ModuleUnitLowering unit;
        const HirModule* moduleHir = nullptr;
        if (art->index == mainModuleIndex && mainHir != nullptr) {
            moduleHir = mainHir;
        } else {
            unit = lowerModuleUnit(art->index);
            if (!unit.hir) {
                return fail(); // диагностика уже выдана
            }
            moduleHir = &*unit.hir;
        }
        collectTypesInAst(readTypes, moduleHir->nodes(), programUsedTypes);
        ModuleHeaderProjection proj = projectModuleHeader(art->index, semantics, packageHeaderOf);
        if (m_ctx.diag().errorCount() > 0) {
            return fail();
        }
        if (!programHeaderIdx.has_value()) {
            MapperFile idx = m_ctx.source().addOutput(programHeaderName);
            if (idx.isInvalid()) {
                m_ctx.diag().reportError(pipeline::ErrorId::OutputFile, MapperRange{}, programHeaderName);
                return fail();
            }
            programHeaderIdx = idx;
        }
        HeaderEmission he = emitModuleHeaderInto(*moduleHir, art->index, proj, *programHeaderIdx, programHeaderPath, !programHeaderStarted, representations,
                                                 /*suppressMapping=*/art->index == mainModuleIndex && !multiModuleProgram);
        if (m_ctx.diag().errorCount() > 0) {
            return fail();
        }
        out.packageHeaders.insert(out.packageHeaders.end(), he.packageHeaders.begin(), he.packageHeaders.end());
        out.linkLibs.insert(out.linkLibs.end(), he.linkLibs.begin(), he.linkLibs.end());
        programHeaderStarted = true;
        // Тела пользовательских модулей дописываются в главный TU (main уже эмитирован).
        if (art->index == mainModuleIndex || !art->hasOutOfLine) {
            continue;
        }
        backend::HeaderArtifact moduleHeader;
        moduleHeader.path = programHeaderPath;
        moduleHeader.publishedDeclarations = proj.publishedDeclarations;
        moduleHeader.headerDeclIds = proj.headerDeclIds;
        backend::CppArtifact codegen =
            backend::emitCppArtifact(services, backend::CodegenRequest{*moduleHir, backend::CppTarget{m_program_cppt_idx, programCpptPath, /*deferSave=*/true},
                                                                       /*entryFunctionName=*/std::nullopt, /*programRecord=*/{}, &moduleHeader, modes,
                                                                       /*representations=*/representations,
                                                                       /*deferSave=*/true, /*prependSelfInclude=*/false, &packageHeaderOf});
        out.packageHeaders.insert(out.packageHeaders.end(), codegen.packageHeaders.begin(), codegen.packageHeaders.end());
        out.linkLibs.insert(out.linkLibs.end(), codegen.linkLibs.begin(), codegen.linkLibs.end());
    }
    // Заголовок пакета program (пишется без собственного `.mapt`: делит stem с главным `.cppt`).
    if (programHeaderIdx.has_value()) {
        if (!saveCppAndEmbedSourceMap(m_ctx.runServices(), *programHeaderIdx, programHeaderPath, m_opts.verbose, /*program_record=*/{},
                                      /*embed_source_map=*/false, /*trust_options=*/{}, /*write_src_map=*/false)) {
            return fail();
        }
        out.headerPaths.push_back(programHeaderPath);
    }
    // Единственная запись главного TU программы (main + тела пользовательских модулей). Главный TU
    // адресуется потребителями как основной `.cppt` (`CppTarget::path`), поэтому в `cpptPaths`
    // (дополнительные TU пакетов) не входит.
    if (!m_program_cppt_idx.isInvalid()) {
        const std::string program_record = buildProgramRecord(std::filesystem::path(m_opts.input_file), loader(), mainModuleIndex, m_opts);
        if (!saveCppAndEmbedSourceMap(m_ctx.runServices(), m_program_cppt_idx, programCpptPath, m_opts.verbose, program_record, m_opts.embed_source_map,
                                      codegenArgsRecord(m_opts))) {
            return fail();
        }
    }
    // --- Пакет stdlib: заголовок + тела stdlib-модулей в отдельный `.cppt` ---
    // Гейт публикации: из stdlib объявляются только типы, используемые (транзитивно) программой.
    const std::set<DeclId> suppressedStdlibDecls = computeSuppressedStdlibDecls(loader(), readTypes, programUsedTypes);
    std::optional<MapperFile> stdlibHeaderIdx;
    std::optional<MapperFile> stdlibCpptIdx;
    bool stdlibHeaderStarted = false;
    bool stdlibCpptStarted = false;
    for (const ModuleArtifact* art : stdlibMods) {
        ModuleUnitLowering unit = lowerModuleUnit(art->index);
        if (!unit.hir) {
            return fail();
        }
        ModuleHeaderProjection proj = projectModuleHeader(art->index, semantics, packageHeaderOf, suppressedStdlibDecls);
        if (m_ctx.diag().errorCount() > 0) {
            return fail();
        }
        if (!stdlibHeaderIdx.has_value()) {
            MapperFile idx = m_ctx.source().addOutput(stdlibHeaderName);
            if (idx.isInvalid()) {
                m_ctx.diag().reportError(pipeline::ErrorId::OutputFile, MapperRange{}, stdlibHeaderName);
                return fail();
            }
            stdlibHeaderIdx = idx;
        }
        HeaderEmission he = emitModuleHeaderInto(*unit.hir, art->index, proj, *stdlibHeaderIdx, stdlibHeaderPath, !stdlibHeaderStarted);
        if (m_ctx.diag().errorCount() > 0) {
            return fail();
        }
        out.packageHeaders.insert(out.packageHeaders.end(), he.packageHeaders.begin(), he.packageHeaders.end());
        out.linkLibs.insert(out.linkLibs.end(), he.linkLibs.begin(), he.linkLibs.end());
        stdlibHeaderStarted = true;
        if (!art->hasOutOfLine) {
            continue;
        }
        if (!stdlibCpptIdx.has_value()) {
            MapperFile idx = m_ctx.source().addOutput(stdlibCpptPath.filename().string());
            if (idx.isInvalid()) {
                m_ctx.diag().reportError(pipeline::ErrorId::OutputFile, MapperRange{}, stdlibCpptPath.filename().string());
                return fail();
            }
            stdlibCpptIdx = idx;
        }
        backend::HeaderArtifact moduleHeader;
        moduleHeader.path = stdlibHeaderPath;
        moduleHeader.publishedDeclarations = proj.publishedDeclarations;
        moduleHeader.headerDeclIds = proj.headerDeclIds;
        backend::CppArtifact codegen = backend::emitCppArtifact(
            services, backend::CodegenRequest{*unit.hir, backend::CppTarget{*stdlibCpptIdx, stdlibCpptPath, /*deferSave=*/true},
                                              /*entryFunctionName=*/std::nullopt, /*programRecord=*/{}, &moduleHeader, modes, /*representations=*/nullptr,
                                              /*deferSave=*/true, /*prependSelfInclude=*/!stdlibCpptStarted, &packageHeaderOf});
        stdlibCpptStarted = true;
        out.packageHeaders.insert(out.packageHeaders.end(), codegen.packageHeaders.begin(), codegen.packageHeaders.end());
        out.linkLibs.insert(out.linkLibs.end(), codegen.linkLibs.begin(), codegen.linkLibs.end());
    }
    if (stdlibHeaderIdx.has_value()) {
        if (!saveCppAndEmbedSourceMap(m_ctx.runServices(), *stdlibHeaderIdx, stdlibHeaderPath, m_opts.verbose, /*program_record=*/{},
                                      /*embed_source_map=*/false, /*trust_options=*/{}, /*write_src_map=*/false)) {
            return fail();
        }
        out.headerPaths.push_back(stdlibHeaderPath);
    }
    if (stdlibCpptIdx.has_value()) {
        if (!saveCppAndEmbedSourceMap(m_ctx.runServices(), *stdlibCpptIdx, stdlibCpptPath, m_opts.verbose, /*program_record=*/{},
                                      /*embed_source_map=*/m_opts.embed_source_map, codegenArgsRecord(m_opts))) {
            return fail();
        }
        out.cpptPaths.push_back(stdlibCpptPath);
    }
    return out;
}

} // namespace trust
