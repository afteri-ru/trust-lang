// Runtime backend plugin: C++ code generator (libtrust-cpp.so).
// Плагин владеет всем C++-выводом ([backend.boundary-by-tool]): стадия `Cpp` (главный TU), проекция заголовка и
// пакетная эмиссия (`.hppt`/`.cppt`). Host передаёт данные и оркестрирует (пути/запись/порядок).
#include "pipeline/backend/backend_abi.hpp"

#include "ast/ast_nodes.hpp"
#include "ast/declaration_ids.hpp"
#include "pipeline/backend/backend_stage_id.hpp"
#include "pipeline/modules/diag.hpp"
#include "pipeline/sourcemap/source_map.hpp"
#include "session/run_services.hpp"
#include "syntax/parser.h"
#include "target/decl_cpp_facts.hpp"
#include "transpiler/emit/decl_emit.hpp"
#include "transpiler/transpiler.hpp"
#include "utils/error.hpp"
#include "utils/utils.hpp"

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <iterator>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace trust::backend {

namespace {

/// Публикация объявления заголовком: ключ — `DeclId` ([identity.declaration-determinism]), не адрес узла.
void publishDeclId(std::set<DeclId>& published, const AstNodeBase& node) {
    const DeclId id = declarationIdOf(node);
    EXPECT(id.isValid() && "published declaration must carry DeclId ([identity.declaration-determinism])");
    published.insert(id);
}

/// Прокидывает целевое C++-имя/alias с ОПРЕДЕЛЕНИЯ на forward-объявление (единый символ).
void propagateDefinitionName(DeclCppFacts& facts, const AstNodeBase& forward, const AstNodeBase& definition) {
    const DeclId forwardId = declarationIdOf(forward);
    const DeclId definitionId = declarationIdOf(definition);
    if (!forwardId.isValid()) {
        return;
    }
    const std::string_view defCpp = facts.cppNameOf(definitionId);
    if (!defCpp.empty() && facts.cppNameOf(forwardId).empty()) {
        facts.setCppName(forwardId, std::string(defCpp));
    }
    const std::string_view defAlias = facts.cppAliasNameOf(definitionId);
    if (!defAlias.empty() && facts.cppAliasNameOf(forwardId).empty()) {
        facts.setCppAliasName(forwardId, std::string(defAlias));
    }
}

/// Прокидывает целевые имена всех forward→definition пар входа.
void propagateForwardNames(BackendServices& services, const CppHeaderInput& input) {
    for (const CppForwardName& item : input.forwardNames) {
        if (item.forward && item.definition) {
            propagateDefinitionName(services.mutableTargetFacts, *item.forward, *item.definition);
        }
    }
}

/// C++-проекция интерфейса модуля ([backend.boundary-by-tool]): что публикует заголовок и что тело обязано быть в нём.
ModuleHeaderProjection projectHeader(BackendServices& services, ModuleIndex moduleIdx, const CppHeaderInput& input,
                                     const PackageHeaderResolver& packageHeaderOf) {
    DeclCppFacts& facts = services.mutableTargetFacts;
    const AttrPool& attrs = services.services.attrs();
    ModuleHeaderProjection projection;
    const std::string selfPackage = packageHeaderOf(moduleIdx);
    const auto addPackageInclude = [&](const std::string& include) {
        if (include.empty()) {
            return;
        }
        if (std::find(projection.packageIncludes.begin(), projection.packageIncludes.end(), include) == projection.packageIncludes.end()) {
            projection.packageIncludes.push_back(include);
        }
    };
    const auto addOwnerInclude = [&](ModuleIndex owner) {
        const std::string ownerPackage = packageHeaderOf(owner);
        if (ownerPackage != selfPackage) {
            addPackageInclude(ownerPackage);
        }
    };
    for (const CppHeaderExport& entry : input.exports) {
        if (entry.node && entry.node->module.isValid() && entry.node->module != moduleIdx) {
            addOwnerInclude(entry.node->module);
        }
    }
    for (const CppHeaderExport& entry : input.exports) {
        if (!entry.node) {
            continue;
        }
        if (entry.node->module != moduleIdx) {
            continue;
        }
        if (entry.node->is<FuncDecl>() && entry.node->as<FuncDecl>()->aliasKind() != AliasKind::None) {
            const FuncDecl& fn = *entry.node->as<FuncDecl>();
            EXPECT(fn.aliasKind() == AliasKind::Name && "export set must not contain namespace/module alias");
            const AstNodeBase* target = fn.aliasTarget().get();
            if (target != nullptr && target->is<IdentName>() && target->as<IdentName>()->moduleRef.has_value() &&
                *target->as<IdentName>()->moduleRef != moduleIdx) {
                addOwnerInclude(*target->as<IdentName>()->moduleRef);
            }
            continue;
        }
        if (entry.node->is<FuncDecl>()) {
            const FuncDecl& fn = *entry.node->as<FuncDecl>();
            const AstNodePtr& definition = entry.definition;
            if (definition) {
                propagateDefinitionName(facts, *entry.node, *definition);
            }
            const FuncDecl& definitionFn = definition ? *definition->as<FuncDecl>() : fn;
            const bool bodyInHeader = bodyMustBeInModuleHeader(fn, attrs) || bodyMustBeInModuleHeader(definitionFn, attrs);
            facts.setBodyInHeader(declarationIdOf(*entry.node), bodyInHeader);
            if (definition) {
                facts.setBodyInHeader(declarationIdOf(*definition), bodyInHeader);
            }
            if (bodyInHeader) {
                if (!definition) {
                    const bool generic = fn.m_templateParams.has_value() && !fn.m_templateParams->empty();
                    const bool native = fn.isNativeImport();
                    if (!generic && !native) {
                        services.services.diag().reportError(pipeline::ErrorId::ExportedComptime, fn.range(), entry.qualifiedName);
                    }
                    continue;
                }
                projection.headerNodes.push_back(definition);
                publishDeclId(projection.headerDeclIds, *entry.node);
                publishDeclId(projection.headerDeclIds, *definition);
                projection.publishedDeclarations.push_back(definition.get());
                continue;
            }
            projection.headerNodes.push_back(entry.node);
            publishDeclId(projection.headerDeclIds, *entry.node);
            if (definition) {
                publishDeclId(projection.headerDeclIds, *definition);
            }
            continue;
        }
        const bool is_type = entry.node->kind() == ParserToken::Kind::TypeDecl;
        if (is_type) {
            projection.publishedDeclarations.push_back(entry.node.get());
            if (input.suppressedDecls.count(declarationIdOf(*entry.node)) != 0) {
                continue;
            }
        }
        projection.headerNodes.push_back(entry.node);
        publishDeclId(projection.headerDeclIds, *entry.node);
    }
    return projection;
}

CppArtifact emitCppUnit(BackendServices& services, const StageContext& stage, const CppTarget& target, const HeaderArtifact* moduleHeader,
                        bool prependSelfInclude) {
    EXPECT(!target.index.isInvalid() && "CppTarget::index must be a valid output file");
    const HirModule& hir = stage.requireHir();
    CodegenServices codegen = services.services;
    CppTranspiler transpiler(codegen, codegenModes(stage.modes, services.services.opts()), target.representations);
    if (target.packageHeaderOf != nullptr) {
        const PackageHeaderResolver* resolver = target.packageHeaderOf;
        transpiler.configurePackageHeaders([resolver](ModuleIndex module) { return (*resolver)(module); });
    }
    if (target.entryFunctionName.has_value()) {
        transpiler.configureSingleFile(true, *target.entryFunctionName);
    }
    if (moduleHeader != nullptr) {
        transpiler.configureModuleUnit(moduleHeader->path.filename().string(), moduleHeader->projection.publishedDeclarations,
                                       moduleHeader->projection.headerDeclIds, prependSelfInclude);
    }
    transpiler.generateToFile(hir, target.index);

    CppArtifact artifact;
    artifact.index = target.index;
    artifact.path = target.path;
    artifact.deps.packageHeaders.assign(transpiler.packageHeaders().begin(), transpiler.packageHeaders().end());
    artifact.deps.linkLibs.assign(transpiler.linkLibs().begin(), transpiler.linkLibs().end());
    artifact.entryParams = transpiler.entryParams();
    artifact.sawEntry = transpiler.sawEntry();
    if (services.services.diag().errorCount() > 0) {
        return artifact;
    }
    if (!target.deferSave && !target.path.empty()) {
        if (!saveCppAndEmbedSourceMap(services.services, artifact.index, target.path, services.opts.verbose, target.programRecord,
                                      /*embed_source_map=*/services.opts.embed_source_map, target.codegenArgsRecord)) {
            return artifact;
        }
        if (services.opts.verbose) {
            trust::errs() << "info: generated " << target.path << "\n";
        }
        artifact.saved = true;
    }
    return artifact;
}

StageOutcome runCppPluginStage(StageId kind, BackendServices& services, const BackendRequest& req, StageOutputs& out) {
    EXPECT(kind == StageId::Cpp && "cpp plugin stage runner invoked for a foreign stage");
    const CppTarget& cppTarget = req.requireSlot<&BackendRequest::cpp>("cpp stage requested without CppTarget");
    HeaderArtifact mainHeaderArtifact;
    const HeaderArtifact* moduleHeader = nullptr;
    if (!cppTarget.selfContained && cppTarget.mainHeaderInput != nullptr) {
        propagateForwardNames(services, *cppTarget.mainHeaderInput);
        EXPECT(cppTarget.packageHeaderOf != nullptr && "C++ module stage requires the package header resolver");
        const ModuleIndex module = cppTarget.mainHeaderInput->module;
        mainHeaderArtifact.path = std::filesystem::path((*cppTarget.packageHeaderOf)(module));
        mainHeaderArtifact.projection = projectHeader(services, module, *cppTarget.mainHeaderInput, *cppTarget.packageHeaderOf);
        moduleHeader = &mainHeaderArtifact;
    }
    out.cpp = emitCppUnit(services, req.ctx, cppTarget, moduleHeader, /*prependSelfInclude=*/true);
    const bool write_failed = !cppTarget.deferSave && !cppTarget.path.empty() && !out.cpp->saved;
    return (services.services.diag().errorCount() > 0 || write_failed) ? StageOutcome::Error : StageOutcome::Done;
}

CppPackageResult generatePackageImpl(BackendServices& services, const CppPackageRequest& request) {
    EXPECT(request.stage != nullptr && "cpp package request requires the stage context");
    EXPECT(request.units != nullptr && "cpp package request requires units");
    EXPECT(request.packageHeaderOf != nullptr && "cpp package request requires the package header resolver");
    const StageContext& stage = *request.stage;
    CppPackageResult result;
    const auto mergeDeps = [&](const PackageDeps& deps) {
        result.deps.packageHeaders.insert(result.deps.packageHeaders.end(), deps.packageHeaders.begin(), deps.packageHeaders.end());
        result.deps.linkLibs.insert(result.deps.linkLibs.end(), deps.linkLibs.begin(), deps.linkLibs.end());
    };
    bool headerStarted = false;
    bool cpptStarted = false;
    if (request.standalone) {
        EXPECT(request.units != nullptr && !request.units->empty());
        const CppPackageUnit& unit = request.units->front();
        EXPECT(unit.hir != nullptr && "standalone cpp emit requires HIR");
        const StageContext unitStage{.hir = unit.hir, .mir = nullptr, .modes = stage.modes, .mainModuleIndex = stage.mainModuleIndex};
        const CppTarget unitTarget{.index = request.cpptIdx,
                                   .path = {},
                                   .deferSave = true,
                                   .representations = request.representations,
                                   .packageHeaderOf = request.packageHeaderOf,
                                   .selfContained = true,
                                   .entryFunctionName = request.entryFunctionName};
        CppArtifact codegen = emitCppUnit(services, unitStage, unitTarget, /*moduleHeader=*/nullptr, /*prependSelfInclude=*/false);
        mergeDeps(codegen.deps);
        return result;
    }
    for (const CppPackageUnit& unit : *request.units) {
        EXPECT(unit.hir != nullptr && "cpp package unit requires HIR");
        propagateForwardNames(services, unit.headerInput);
        const StageContext unitStage{.hir = unit.hir, .mir = nullptr, .modes = stage.modes, .mainModuleIndex = stage.mainModuleIndex};
        ModuleHeaderProjection projection = projectHeader(services, unit.module, unit.headerInput, *request.packageHeaderOf);
        if (services.services.diag().errorCount() > 0) {
            return result;
        }
        if (!request.headerIdx.isInvalid()) {
            CodegenServices codegen = services.services;
            CppTranspiler transpiler(codegen, codegenModes(stage.modes, services.services.opts()), request.representations);
            transpiler.generateHeaderToFile(*unit.hir, request.headerIdx, unit.module, projection.headerNodes, projection.packageIncludes,
                                            projection.headerDeclIds, request.headerName, !headerStarted);
            headerStarted = true;
            PackageDeps deps;
            deps.packageHeaders.assign(transpiler.packageHeaders().begin(), transpiler.packageHeaders().end());
            deps.linkLibs.assign(transpiler.linkLibs().begin(), transpiler.linkLibs().end());
            mergeDeps(deps);
            if (services.services.diag().errorCount() > 0) {
                return result;
            }
        }
        if (unit.isMain || !unit.hasOutOfLine) {
            continue;
        }
        EXPECT(!request.cpptIdx.isInvalid() && "cpp package out-of-line unit requires a cpp target mapper");
        HeaderArtifact moduleHeader;
        moduleHeader.path = request.headerPath;
        moduleHeader.projection = std::move(projection);
        const CppTarget unitTarget{
            .index = request.cpptIdx, .path = {}, .deferSave = true, .representations = request.representations, .packageHeaderOf = request.packageHeaderOf};
        CppArtifact codegen = emitCppUnit(services, unitStage, unitTarget, &moduleHeader, unit.prependSelfInclude && !cpptStarted);
        cpptStarted = true;
        mergeDeps(codegen.deps);
    }
    return result;
}

void fillCppAbi(BackendAbi& abi) {
    static const CppCodegenOps ops{&generatePackageImpl};
    abi.runStage = &runCppPluginStage;
    abi.roleOps.cpp = &ops;
}

} // namespace

TRUST_BACKEND_PLUGIN_ENTRY(Cpp, fillCppAbi)

} // namespace trust::backend
