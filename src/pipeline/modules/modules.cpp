#include "pipeline/modules/diag.hpp"

// Модульные единицы трансляции: корневой узел, прогон модуля, выводы и файлы.
#include "pipeline/pipeline.hpp"
#include "ast/declaration_ids.hpp"
#include "ast/definitions.hpp"
#include "diag/diag.hpp"
#include "pipeline/backend/backend_abi.hpp"
#include "pipeline/backend/backend_plugin.hpp"
#include "pipeline/backend/stages.hpp"
#include "pipeline/modules/artifacts.hpp"
#include "pipeline/modules/module_order.hpp"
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
#include "semantic/diag.hpp"
#include "session/context.hpp"
#include "syntax/term/term.h"
#include "types/type_read.hpp"
#include "types/types.hpp"
#include "utils/error.hpp"
#include "utils/strings.hpp"
#include "utils/utils.hpp"
#include <algorithm>
#include <filesystem>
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

/// Прямые импорты модуля: индексы из существующих AST-узлов импорта.
void collectDirectModuleImports(const AstNodePtr& node, std::vector<ModuleIndex>& out) {
    if (!node) {
        return;
    }
    if (node->kind() == ParserToken::Kind::ModuleDecl) {
        const auto& mn = static_cast<const ModuleNode&>(*node);
        if (mn.isImport()) {
            for (const ModuleIndex imported : mn.moduleIndices()) {
                out.push_back(imported);
            }
            return;
        }
    }
    for (const AstNodePtr& child : node->children()) {
        collectDirectModuleImports(child, out);
    }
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
    // Top-level функция модуля с тем же именем, что видимый импортированный НАТИВНЫЙ C/C++
    // символ, эмитится в глобальную C++-область и может перекрыть C-символ (напр. `round`:
    // `std::round` внутри вызывает `::round` → рекурсия). Предупреждаем, а не меняем ABI (R21).
    for (std::size_t i = 0; i < loader().moduleCount(); ++i) {
        const ModuleIndex idx{i};
        if (!loader().isLoaded(idx)) {
            continue;
        }
        std::vector<ModuleIndex> imported;
        for (const AstNodePtr& node : loader().bodyAst(idx)) {
            collectDirectModuleImports(node, imported);
        }
        std::unordered_map<std::string, std::string> nativeNames;
        for (const ModuleIndex importedIdx : imported) {
            if (!loader().isLoaded(importedIdx)) {
                continue;
            }
            for (const ExportEntry& entry : loader().interfaceFacts(importedIdx).entries) {
                if (!entry.node || !entry.node->is<FuncDecl>()) {
                    continue;
                }
                const auto& fn = *entry.node->as<FuncDecl>();
                if (!fn.bindsNativeCpp()) {
                    continue;
                }
                nativeNames.emplace(std::string(utils::shortNameOf(entry.qualifiedName)), entry.qualifiedName);
            }
        }
        if (nativeNames.empty() || loader().isStdlibModule(idx)) {
            continue;
        }
        for (const ExportEntry& entry : loader().interfaceFacts(idx).entries) {
            if (!isCollisionRelevantFunction(entry.node) || (entry.node->module.isValid() && entry.node->module != idx)) {
                continue;
            }
            if (utils::isQualifiedName(entry.qualifiedName)) {
                continue; // уже в namespace — глобального C++-символа не создаёт
            }
            const auto native = nativeNames.find(entry.qualifiedName);
            if (native == nativeNames.end()) {
                continue;
            }
            // E2: ошибка (не только предупреждение) + fix-it обёртки в явный namespace `Ns:: { ... }`.
            const MapperRange declRange = entry.node->range();
            auto* reportEntry = m_ctx.diag().report(Severity::Error, declRange, semantic::DiagId::GlobalNameCollision,
                                                    "top-level function '{}' has the same name as imported native C/C++ symbol '{}'; wrap it in an explicit "
                                                    "namespace ('Ns:: {{ ... }}') to avoid shadowing the C symbol (e.g. std::round calling ::round)",
                                                    entry.qualifiedName, native->second);
            m_ctx.diag().fixit(reportEntry, MapperRange{declRange.begin, declRange.begin}, "Ns:: { ");
            m_ctx.diag().fixit(reportEntry, MapperRange{declRange.end, declRange.end}, " };");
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
    if (!result.isValid() || m_ctx.diag().errorCount() > 0 || !result.artifacts.cpp) {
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
    if (!result.isValid() || m_ctx.diag().errorCount() > 0 || !result.artifacts.llvm) {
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
    // stdlib (stdlib-модули). Эмиссию/проекцию выполняет C++-плагин (R60); host готовит данные,
    // выделяет output-записи и пишет файлы по target-путям (R40).
    const std::filesystem::path programCpptPath = computeCpptPath(m_opts);
    const std::filesystem::path stdlibCpptPath = computeStdlibCpptPath(m_opts);
    const backend::CppCodegenOps* cppOps = m_registry.tryOps<backend::CppCodegenOps>(backend::BackendId::Cpp);
    if (cppOps == nullptr) {
        out.ok = false;
        return out;
    }
    backend::BackendServices services{m_ctx.runServices(), m_opts, m_ctx.declCppFacts()};
    const analysis::BehavioralModes modes = semantic::behavioralModesFromOptions(m_ctx.opts());
    const PackageHeaders package_headers = packageHeaders(loader(), m_opts, mainModuleIndex);
    const PackageHeaderNameContext package_header_ctx{&package_headers, &loader()};
    const backend::PackageHeaderResolver packageHeaderResolver{&package_header_ctx, &packageHeaderNameOf};
    const bool multiModuleProgram = programPackageIsMultiModule(loader(), m_opts, mainModuleIndex);

    // Порядок эмиссии модулей пакета — ТОПОЛОГИЧЕСКИЙ по фактическим импортам (зависимость
    // идёт до зависимого). Индекс загрузки не является порядком зависимостей: он лишь порядок
    // обнаружения модулей загрузчиком. Граф импортов берём из существующих AST-узлов импорта
    // (`ModuleNode::isImport` + `moduleIndices`) — второго хранилища зависимостей нет (R1).
    const std::vector<ModuleArtifact> artifacts = moduleArtifactSet(loader(), m_opts, mainModuleIndex);
    std::vector<const ModuleArtifact*> programMods;
    std::vector<const ModuleArtifact*> stdlibMods;
    for (const ModuleArtifact& a : artifacts) {
        (a.isStdlib ? stdlibMods : programMods).push_back(&a);
    }
    const auto collectImports = [&](const AstNodePtr& node, std::vector<ModuleIndex>& out) { collectDirectModuleImports(node, out); };
    const auto orderModules = [&](std::vector<const ModuleArtifact*>& modules) {
        if (modules.size() <= 1) {
            return;
        }
        std::vector<ModuleOrderNode> nodes;
        nodes.reserve(modules.size());
        for (const ModuleArtifact* module : modules) {
            ModuleOrderNode node;
            node.index = module->index.value;
            node.isMain = module->isMain;
            for (const AstNodePtr& importNode : loader().bodyAst(module->index)) {
                std::vector<ModuleIndex> imported;
                collectImports(importNode, imported);
                for (const ModuleIndex dep : imported) {
                    node.dependencies.push_back(dep.value);
                }
            }
            nodes.push_back(std::move(node));
        }
        std::unordered_map<std::uint32_t, const ModuleArtifact*> byIndex;
        for (const ModuleArtifact* module : modules) {
            byIndex[module->index.value] = module;
        }
        std::vector<const ModuleArtifact*> ordered;
        ordered.reserve(modules.size());
        for (const std::uint32_t index : topologicalModuleOrder(nodes)) {
            const auto it = byIndex.find(index);
            if (it == byIndex.end()) {
                FAULT("topological module order references unknown module index {}", index);
            }
            ordered.push_back(it->second);
        }
        modules = std::move(ordered);
    };
    orderModules(programMods);
    orderModules(stdlibMods);

    struct PackageSpec {
        const std::vector<const ModuleArtifact*>* modules = nullptr;
        std::filesystem::path headerPath;
        std::string headerName;
        std::filesystem::path cpptPath;
        MapperFile cpptIdx{};
        const representation::RepresentationTable* representations = nullptr;
        const std::set<DeclId>* suppressedDecls = nullptr;
        const HirModule* mainHir = nullptr;
        ModuleIndex mainModuleIndex{};
        bool moduleBodyPrependsHeader = false;
        bool suppressMainHeaderMapping = false;
        bool publishCppt = false;
        std::string cpptProgramRecord;
        std::set<TypeId>* collectUsedTypes = nullptr;
    };
    const std::set<DeclId> noSuppressed;

    const auto emitPackage = [&](PackageSpec& spec) -> bool {
        const std::set<DeclId>& suppressed = spec.suppressedDecls != nullptr ? *spec.suppressedDecls : noSuppressed;
        std::vector<ModuleUnitLowering> lowerings;
        lowerings.reserve(spec.modules->size());
        std::vector<backend::CppPackageUnit> units;
        units.reserve(spec.modules->size());
        for (const ModuleArtifact* art : *spec.modules) {
            const bool isMain = spec.mainHir != nullptr && art->index == spec.mainModuleIndex;
            const HirModule* moduleHir = nullptr;
            if (isMain) {
                moduleHir = spec.mainHir;
            } else {
                lowerings.push_back(lowerModuleUnit(art->index));
                if (!lowerings.back().hir) {
                    return false;
                }
                moduleHir = &*lowerings.back().hir;
            }
            if (spec.collectUsedTypes != nullptr) {
                collectTypesInAst(readTypes, moduleHir->nodes(), *spec.collectUsedTypes);
            }
            backend::CppPackageUnit unit;
            unit.module = art->index;
            unit.hir = moduleHir;
            unit.isMain = isMain;
            unit.hasOutOfLine = art->hasOutOfLine;
            unit.suppressHeaderMapping = art->index == spec.mainModuleIndex && spec.suppressMainHeaderMapping;
            unit.prependSelfInclude = spec.moduleBodyPrependsHeader;
            unit.headerInput = buildCppHeaderInput(loader(), semantics, art->index, suppressed);
            units.push_back(std::move(unit));
        }
        if (units.empty()) {
            return true;
        }
        MapperFile headerIdx = m_ctx.source().addOutput(spec.headerName);
        if (headerIdx.isInvalid()) {
            m_ctx.diag().reportError(pipeline::ErrorId::OutputFile, MapperRange{}, spec.headerName);
            return false;
        }
        bool needCppt = !spec.cpptIdx.isInvalid();
        for (const backend::CppPackageUnit& unit : units) {
            if (!unit.isMain && unit.hasOutOfLine) {
                needCppt = true;
                break;
            }
        }
        MapperFile cpptIdx = spec.cpptIdx;
        if (needCppt && cpptIdx.isInvalid()) {
            cpptIdx = m_ctx.source().addOutput(spec.cpptPath.filename().string());
            if (cpptIdx.isInvalid()) {
                m_ctx.diag().reportError(pipeline::ErrorId::OutputFile, MapperRange{}, spec.cpptPath.filename().string());
                return false;
            }
        }
        const backend::StageContext stage_ctx{.hir = spec.mainHir, .mir = nullptr, .modes = modes, .mainModuleIndex = spec.mainModuleIndex};
        backend::CppPackageRequest request;
        request.stage = &stage_ctx;
        request.representations = spec.representations;
        request.packageHeaderOf = &packageHeaderResolver;
        request.headerPath = spec.headerPath;
        request.headerName = spec.headerName;
        request.headerIdx = headerIdx;
        request.cpptIdx = cpptIdx;
        request.units = &units;
        backend::CppPackageResult generated = cppOps->generatePackage(services, request);
        if (m_ctx.diag().errorCount() > 0) {
            return false;
        }
        out.deps.packageHeaders.insert(out.deps.packageHeaders.end(), generated.deps.packageHeaders.begin(), generated.deps.packageHeaders.end());
        out.deps.linkLibs.insert(out.deps.linkLibs.end(), generated.deps.linkLibs.begin(), generated.deps.linkLibs.end());
        // Пакетный заголовок делит stem с `.cppt` пакета, поэтому свой `.mapt` не пишется.
        if (!saveCppAndEmbedSourceMap(m_ctx.runServices(), headerIdx, spec.headerPath, m_opts.verbose, /*program_record=*/{}, /*embed_source_map=*/false,
                                      /*trust_options=*/{}, /*write_src_map=*/false)) {
            return false;
        }
        out.headerPaths.push_back(spec.headerPath);
        if (!cpptIdx.isInvalid()) {
            if (!saveCppAndEmbedSourceMap(m_ctx.runServices(), cpptIdx, spec.cpptPath, m_opts.verbose, spec.cpptProgramRecord, m_opts.embed_source_map,
                                          codegenArgsRecord(m_opts))) {
                return false;
            }
            if (spec.publishCppt) {
                out.cpptPaths.push_back(spec.cpptPath);
            }
        }
        return true;
    };
    std::set<TypeId> programUsedTypes;
    PackageSpec programPkg;
    programPkg.modules = &programMods;
    programPkg.headerPath = package_headers.programPath;
    programPkg.headerName = package_headers.programName;
    programPkg.cpptPath = programCpptPath;
    programPkg.cpptIdx = m_program_cppt_idx;
    programPkg.representations = representations;
    programPkg.mainHir = mainHir;
    programPkg.mainModuleIndex = mainModuleIndex;
    programPkg.suppressMainHeaderMapping = !multiModuleProgram;
    programPkg.collectUsedTypes = &programUsedTypes;
    if (!m_program_cppt_idx.isInvalid()) {
        programPkg.cpptProgramRecord = buildProgramRecord(std::filesystem::path(m_opts.input_file), loader(), mainModuleIndex, m_opts);
    }
    if (!emitPackage(programPkg)) {
        out.ok = false;
        return out;
    }

    const std::set<DeclId> suppressedStdlibDecls = computeSuppressedStdlibDecls(loader(), readTypes, programUsedTypes);
    PackageSpec stdlibPkg;
    stdlibPkg.modules = &stdlibMods;
    stdlibPkg.headerPath = package_headers.stdlibPath;
    stdlibPkg.headerName = package_headers.stdlibName;
    stdlibPkg.cpptPath = stdlibCpptPath;
    stdlibPkg.suppressedDecls = &suppressedStdlibDecls;
    stdlibPkg.moduleBodyPrependsHeader = true;
    stdlibPkg.publishCppt = true;
    if (!emitPackage(stdlibPkg)) {
        out.ok = false;
        return out;
    }
    return out;
}

} // namespace trust
