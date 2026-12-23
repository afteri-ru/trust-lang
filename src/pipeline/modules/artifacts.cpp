#include "pipeline/modules/artifacts.hpp"

#include "ast/ast_nodes.hpp"
#include "ast/declaration_ids.hpp"
#include "location/module_name.hpp"
#include "module_loader/module_export.hpp"
#include "module_loader/module_loader.hpp"
#include "pipeline/paths/paths.hpp"
#include "semantic/semantic_model.hpp"
#include "utils/error.hpp"

#include <cstddef>
#include <string_view>
#include <utility>

namespace trust {

std::vector<ModuleArtifact> moduleArtifactSet(ModuleLoader& loader, const PipelineOpts& opts, ModuleIndex mainModuleIndex) {
    (void)opts; // путь — свойство пакета (computeCpptPath/computeStdlib*Path), не модуля
    std::vector<ModuleArtifact> artifacts;
    artifacts.reserve(loader.moduleCount());
    for (std::size_t i = 0; i < loader.moduleCount(); ++i) {
        const ModuleIndex index{i};
        if (!loader.isLoaded(index)) {
            continue;
        }
        const bool isMain = index == mainModuleIndex;
        const std::string_view logical_name = loader.moduleLogicalName(index);
        const bool importable = !moduleEncodedName(logical_name).empty();
        // Неимпортируемый НЕ-главный модуль артефактов не даёт (диагностика уже выдана загрузчиком).
        // Главный модуль всегда принадлежит пакету program (его `_main_`/top-level тело).
        if (!importable && !isMain) {
            continue;
        }
        ModuleArtifact artifact{index, std::filesystem::path(loader.modulePath(index)), isMain, loader.isStdlibModule(index), false};
        // Модуль с out-of-line определениями входит в `.cppt` своего пакета. Главный модуль
        // всегда эмитится в программу (entry/тело), поэтому признак для него не нужен.
        if (!isMain && importable && loader.interfaceFacts(index).hasOutOfLineDefinitions) {
            artifact.hasOutOfLine = true;
        }
        artifacts.push_back(std::move(artifact));
    }
    return artifacts;
}

PackageHeaders packageHeaders(const ModuleLoader& loader, const PipelineOpts& opts, ModuleIndex mainModuleIndex) {
    PackageHeaders headers;
    headers.programPath = rootModuleHeaderPath(computeBuildDir(opts), loader.moduleLogicalName(mainModuleIndex));
    headers.stdlibPath = computeStdlibHpptPath(opts);
    headers.programName = headers.programPath.filename().string();
    headers.stdlibName = headers.stdlibPath.filename().string();
    return headers;
}

std::string packageHeaderNameOf(const void* ctx, ModuleIndex owner) {
    EXPECT(ctx != nullptr && "package header resolver requires its context");
    const auto& context = *static_cast<const PackageHeaderNameContext*>(ctx);
    EXPECT(context.headers != nullptr && context.loader != nullptr && "package header resolver context is incomplete");
    return context.loader->isStdlibModule(owner) ? context.headers->stdlibName : context.headers->programName;
}

bool moduleHasEntryFunction(ModuleLoader& loader, ModuleIndex moduleIdx) {
    for (const AstNodePtr& node : loader.bodyAst(moduleIdx)) {
        if (!node || !node->is<FuncDecl>()) {
            continue;
        }
        const HasText* text = node->as_text();
        if (text != nullptr && std::string_view(text->text()).ends_with(moduleEntrySuffix())) {
            return true;
        }
    }
    return false;
}

backend::CppHeaderInput buildCppHeaderInput(ModuleLoader& loader, const SemanticModel& semantics, ModuleIndex moduleIdx,
                                            const std::set<DeclId>& suppressedDecls, bool excludeModuleVars) {
    backend::CppHeaderInput input;
    input.module = moduleIdx;
    input.suppressedDecls = suppressedDecls;
    const ModuleInterfaceFacts& interfaceFacts = loader.interfaceFacts(moduleIdx);
    const auto sameOverload = [&semantics](const FuncDecl& a, const FuncDecl& b) { return semantics.canonicalDeclOf(a) == semantics.canonicalDeclOf(b); };
    for (const ExportEntry* entryPtr : interfaceFacts.headerDeclarations(sameOverload)) {
        const ExportEntry& entry = *entryPtr;
        if (!entry.node) {
            continue;
        }
        if (excludeModuleVars && entry.node->is<VarDecl>()) {
            continue;
        }
        backend::CppHeaderExport item;
        item.node = entry.node;
        item.qualifiedName = entry.qualifiedName;
        if (entry.node->is<FuncDecl>()) {
            const FuncDecl& fn = *entry.node->as<FuncDecl>();
            item.definition = fn.hasBody() ? entry.node : interfaceFacts.findFunctionDefinition(entry.qualifiedName, fn, sameOverload);
        }
        input.exports.push_back(std::move(item));
    }
    for (const ExportEntry& entry : interfaceFacts.entries) {
        if (!entry.node || !entry.node->is<FuncDecl>()) {
            continue;
        }
        const FuncDecl& fn = *entry.node->as<FuncDecl>();
        if (fn.hasBody() || !declarationIdOf(*entry.node).isValid()) {
            continue;
        }
        const AstNodePtr definition = interfaceFacts.findFunctionDefinition(entry.qualifiedName, fn, sameOverload);
        if (!definition) {
            continue;
        }
        input.forwardNames.push_back(backend::CppForwardName{entry.node, definition});
    }
    return input;
}

} // namespace trust