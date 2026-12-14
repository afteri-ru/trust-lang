#include "pipeline/modules/diag.hpp"

// Заголовки модулей и emit-вывод (tokens/ast/macros).
#include "pipeline/pipeline.hpp"
#include "pipeline/backend/emit.hpp"
#include "ast/declaration_ids.hpp"
#include "module_loader/module_export.hpp"
#include "module_loader/module_loader.hpp"
#include "semantic/analysis_api.hpp"
#include "session/context.hpp"
#include "syntax/parser.h"
#include "transpiler/transpiler.hpp"
#include "utils/error.hpp"
#include "utils/utils.hpp"
#include <algorithm>
#include <optional>
#include <set>
namespace trust {

namespace {

/// Публикация объявления заголовком: ключ — `DeclId` (R23), не адрес узла.
void publishDeclId(std::set<DeclId>& published, const AstNodeBase& node) {
    const DeclId id = declarationIdOf(node);
    EXPECT(id.isValid() && "published declaration must carry DeclId (R23)");
    published.insert(id);
}

} // namespace
// Заголовок модуля, объявления которого публикует umbrella-`#include` (реэкспорт, алиас цели).
// В агрегации по пакетам include остаётся ТОЛЬКО кросс-пакетным; имя заголовка пакета-владельца
// возвращает `packageIncludeOf` ("" — владелец в пакете самого модуля, include подавляется).
void addPackageInclude(std::vector<std::string>& includes, const std::string& include) {
    if (include.empty()) {
        return;
    }
    if (std::find(includes.begin(), includes.end(), include) == includes.end()) {
        includes.push_back(include);
    }
}

void Pipeline::propagateForwardExportNames(ModuleIndex moduleIdx, const SemanticModel& semantics) {
    const ModuleInterfaceFacts& interfaceFacts = loader().interfaceFacts(moduleIdx);
    const auto sameOverload = [&semantics](const FuncDecl& a, const FuncDecl& b) { return semantics.canonicalDeclOf(a) == semantics.canonicalDeclOf(b); };
    for (const ExportEntry& entry : interfaceFacts.entries) {
        if (!entry.node || !entry.node->is<FuncDecl>()) {
            continue;
        }
        const FuncDecl& fn = *entry.node->as<FuncDecl>();
        if (fn.hasBody()) {
            continue; // определение (или нативный импорт) — экспортное имя уже на нём самом
        }
        const AstNodePtr definition = interfaceFacts.findFunctionDefinition(entry.qualifiedName, fn, sameOverload);
        if (!definition) {
            continue;
        }
        const DeclId forwardId = declarationIdOf(*entry.node);
        const DeclId definitionId = declarationIdOf(*definition);
        if (!forwardId.isValid()) {
            continue;
        }
        const std::string_view defCpp = m_ctx.declCppFacts().cppNameOf(definitionId);
        if (!defCpp.empty() && m_ctx.declCppFacts().cppNameOf(forwardId).empty()) {
            m_ctx.declCppFacts().setCppName(forwardId, std::string(defCpp));
        }
        // Model B(b): C-ABI-имя символа (asm-метка) — тоже на forward, иначе заголовок/вызов разойдутся.
        const std::string_view defAlias = m_ctx.declCppFacts().cppAliasNameOf(definitionId);
        if (!defAlias.empty() && m_ctx.declCppFacts().cppAliasNameOf(forwardId).empty()) {
            m_ctx.declCppFacts().setCppAliasName(forwardId, std::string(defAlias));
        }
    }
}

Pipeline::ModuleHeaderProjection Pipeline::projectModuleHeader(ModuleIndex moduleIdx, const SemanticModel& semantics,
                                                               const std::function<std::string(ModuleIndex)>& packageIncludeOf,
                                                               const std::set<DeclId>& suppressedDecls) {
    m_current_module = moduleIdx; // ICE-контекст: модуль, чей заголовок эмитится
    const ModuleInterfaceFacts& interfaceFacts = loader().interfaceFacts(moduleIdx);
    // Прокидываем экспортные C++-имена определений на их forward-объявления ДО эмиссии любой проекции
    // (в т.ч. одностраничного `.cppt`, для которого эта функция не вызывается).
    propagateForwardExportNames(moduleIdx, semantics);
    ModuleHeaderProjection projection;
    const auto sameOverload = [&semantics](const FuncDecl& a, const FuncDecl& b) { return semantics.canonicalDeclOf(a) == semantics.canonicalDeclOf(b); };
    const std::vector<const ExportEntry*> headerEntries = interfaceFacts.headerDeclarations(sameOverload);
    // Владелец в СВОЁМ пакете не даёт `#include` (его объявления — в том же агрегированном
    // заголовке); владелец чужого пакета — `#include` заголовка пакета-владельца.
    const std::string selfPackage = packageIncludeOf(moduleIdx);
    const auto addOwnerInclude = [&](ModuleIndex owner) {
        const std::string ownerPackage = packageIncludeOf(owner);
        if (ownerPackage != selfPackage) {
            addPackageInclude(projection.packageIncludes, ownerPackage);
        }
    };
    // Umbrella: заголовки РЕЭКСПОРТИРУЕМЫХ модулей и модулей-владельцев АЛИАСОВ интерфейса. В
    // агрегации по пакетам include остаётся ТОЛЬКО кросс-пакетным (свой пакет — "").
    for (const ExportEntry* entryPtr : headerEntries) {
        const ExportEntry& entry = *entryPtr;
        if (entry.node && entry.node->module.isValid() && entry.node->module != moduleIdx) {
            addOwnerInclude(entry.node->module);
        }
    }
    for (const ExportEntry* entryPtr : headerEntries) {
        const ExportEntry& entry = *entryPtr;
        if (!entry.node) {
            continue;
        }
        // Реэкспортированное имя принадлежит модулю-владельцу: его объявление публикует
        // umbrella-`#include` заголовка владельца, здесь оно не эмитится.
        if (entry.node->module != moduleIdx) {
            continue;
        }
        // Алиас имени — не объявление: собственной C++-декларации нет, но цель должна быть
        // объявлена у клиента — включаем заголовок пакета-владельца цели.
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
            AstNodePtr definition;
            if (fn.hasBody()) {
                definition = entry.node;
            } else {
                definition = interfaceFacts.findFunctionDefinition(entry.qualifiedName, fn, sameOverload);
            }
            // A2: `@[export("NAME")]` задаёт C/C++-имя символа на ОПРЕДЕЛЕНИИ. Интерфейсное
            // forward-объявление публикуется заголовком под trust-производным именем — заголовок и
            // символ расходились (сгенерированный C++ не компилировался). Прокидываем экспортное имя
            // на forward-узел: заголовок объявляет фактический ABI-символ. Используется forward-узел
            // (а не определение), чтобы сохранить default-аргументы API-объявления.
            if (definition) {
                const DeclId forwardId = declarationIdOf(*entry.node);
                const DeclId definitionId = declarationIdOf(*definition);
                const std::string_view defCpp = m_ctx.declCppFacts().cppNameOf(definitionId);
                if (!defCpp.empty() && forwardId.isValid() && m_ctx.declCppFacts().cppNameOf(forwardId).empty()) {
                    m_ctx.declCppFacts().setCppName(forwardId, std::string(defCpp));
                }
                // Model B(b): C-ABI-имя символа — тоже публикуется forward-узлом (asm-метка), иначе
                // заголовок и определение разошлись бы по символу.
                const std::string_view defAlias = m_ctx.declCppFacts().cppAliasNameOf(definitionId);
                if (!defAlias.empty() && forwardId.isValid() && m_ctx.declCppFacts().cppAliasNameOf(forwardId).empty()) {
                    m_ctx.declCppFacts().setCppAliasName(forwardId, std::string(defAlias));
                }
            }
            const FuncDecl& definitionFn = definition ? *definition->as<FuncDecl>() : fn;
            const bool bodyInHeader = bodyMustBeInModuleHeader(fn, m_ctx.attrs()) || bodyMustBeInModuleHeader(definitionFn, m_ctx.attrs());
            if (bodyInHeader) {
                if (!definition) {
                    // generic без тела уже диагностирован checkExportedGenericDeclarations.
                    const bool generic = fn.m_templateParams.has_value() && !fn.m_templateParams->empty();
                    const bool native = fn.isNativeImport();
                    if (!generic && !native) {
                        m_ctx.diag().reportError(pipeline::ErrorId::ExportedComptime, fn.range(), entry.qualifiedName);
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
            // Провайдер-гейт на уровне ВКЛЮЧЕНИЯ: тип, не используемый программой (заявлен в
            // `suppressedDecls`, вычисляется пайплайном), НЕ объявляется заголовком — его
            // `@[include]`/C++-класс не эмитятся. При этом `.cppt` его тоже НЕ повторяет:
            // объявление осталось в публикуемом наборе (публикация подавляет повторную эмиссию,
            // `isPublishedByHeader`). Так c++17-зависимые builtin-носители не просачиваются в
            // агрегированный заголовок, пока их тип не использован (R37/R47).
            if (suppressedDecls.count(declarationIdOf(*entry.node)) != 0) {
                continue;
            }
        }
        projection.headerNodes.push_back(entry.node);
        publishDeclId(projection.headerDeclIds, *entry.node);
    }
    return projection;
}

Pipeline::HeaderEmission Pipeline::emitModuleHeaderInto(const HirModule& hir, ModuleIndex moduleIdx, const ModuleHeaderProjection& projection,
                                                        MapperFile headerIdx, const std::filesystem::path& headerPath, bool preamble,
                                                        const representation::RepresentationTable* representations, bool suppressMapping) {
    m_current_module = moduleIdx; // ICE-контекст: модуль, чей заголовок эмитится
    CodegenServices codegen = m_ctx.runServices();
    // Таблица представлений — ТА ЖЕ, что у `.cppt` пакета (иначе сигнатуры заголовка и `.cppt`
    // разойдутся по C++-типу параметра: `trust::Any` vs конкретный вариант → ambiguous overload).
    CppTranspiler transpiler(codegen, codegenBehavioralModes(m_ctx.opts()), representations);
    // Заголовок main при ОДНО-модульном пакете делит объявления с самодостаточным `.cppt`
    // (там они мапятся) → маппинг заголовка подавляется (иначе двойной маппинг trustKey — ICE).
    if (suppressMapping) {
        m_ctx.source().suppressMapping();
    }
    transpiler.generateHeaderToFile(hir, headerIdx, moduleIdx, projection.headerNodes, projection.packageIncludes, projection.headerDeclIds,
                                    headerPath.filename().string(), preamble);
    if (suppressMapping) {
        m_ctx.source().resumeMapping();
    }
    if (m_ctx.diag().errorCount() > 0) {
        return HeaderEmission{}; // диагностика уже выдана
    }
    HeaderEmission emission;
    emission.packageHeaders.assign(transpiler.packageHeaders().begin(), transpiler.packageHeaders().end());
    emission.linkLibs.assign(transpiler.linkLibs().begin(), transpiler.linkLibs().end());
    return emission;
}

int printEmitOutput(const PipelineOpts& opts, Context& ctx, const PipelineResult& result) {
    auto flags = opts.emit_flags;

    if (hasEmitFlag(flags, EmitFlags::Tokens)) {
        EXPECT(result.astNodes.has_value() && "runAst must produce astNodes");
        for (const auto& nodePtr : *result.astNodes) {
            if (nodePtr) {
                const HasText* textNode = nodePtr->as_text();
                trust::outs() << (textNode != nullptr ? textNode->text() : std::string_view{}) << "\t" << ParserToken::name(nodePtr->kind()) << "\n";
            }
        }
        return 0;
    }

    if (hasEmitFlag(flags, EmitFlags::AST)) {
        EXPECT(result.astNodes.has_value() && "runAst must produce astNodes");
        // AST-режим идёт без семантики (ParseAST): HIR в нём не строится, печатается дерево разбора.
        for (const auto& nodePtr : *result.astNodes) {
            if (nodePtr) {
                trust::outs() << nodePtr->dump() << "\n";
            }
        }
        return 0;
    }

    if (hasEmitFlag(flags, EmitFlags::Macros)) {
        // Дамп макроопределений (для отладки/диагностики макропроцессора).
        for (const auto& md : ctx.macroDefs()) {
            trust::outs() << md.name << "\n";
        }
        return 0;
    }

    FAULT("unreachable: printEmitOutput called for emit-flags without matching handler");
    return 1;
}

} // namespace trust
