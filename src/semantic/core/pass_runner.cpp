#include "semantic/diag.hpp"

#include "semantic/core/pass_runner.hpp"

#include "semantic/typer/arg_casts.hpp"
#include "semantic/core/name_resolution.hpp"
#include "semantic/core/macro_expander.hpp"
#include "semantic/verify/verify_typed_ast.hpp"
#include "semantic/verify/representation_checks.hpp"
#include "semantic/verify/ast_checks.hpp"
#include "semantic/verify/lint.hpp"
#include "semantic/verify/naming.hpp"
#include "semantic/verify/function_attrs.hpp"
#include "semantic/ref/stack_check_infer.hpp"
#include "semantic/core/symbol_collector.hpp"
#include "semantic/ref/nativeref.hpp"
#include "semantic/ref/ref_cycle.hpp"
#include "semantic/core/capture_last_result.hpp"
#include "semantic/core/chained_comparison.hpp"
#include "module_api/module_resolver.hpp"
#include "ast/ast_nodes.hpp"
#include "diag/diag.hpp"
#include "types/type_system.hpp"
#include "utils/utils.hpp"
#include <exception>
#include <memory>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

namespace trust {

namespace {

/// Тела импортируемых модулей живут в `ModuleNode::parts()[].body` (вне `children()` корня):
/// пост-семантические проверки обязаны видеть тот же набор узлов, что анализировала семантика.
/// Тело части разделяется между сайтами импорта — дедупликация по адресу вектора.
void collectImportPartRoots(const AstNodeBase* node, std::vector<AstNodePtr>& out, std::unordered_set<const AstNodeBase*>& visited,
                            std::unordered_set<const void*>& seen_bodies, const ModuleResolver* resolver) {
    if (node == nullptr || !visited.insert(node).second) {
        return;
    }
    if (node->kind() == ParserToken::Kind::ModuleDecl) {
        const auto& mn = static_cast<const ModuleNode&>(*node);
        if (mn.isImport()) {
            for (const ModuleNode::ModulePart& part : mn.parts()) {
                if (resolver != nullptr && resolver->isStdlibModule(part.index)) {
                    continue; // stdlib-тела компилируются своим пакетом; их проверки не дублируем
                }
                if (!part.body || !seen_bodies.insert(part.body.get()).second) {
                    continue;
                }
                // Корень — синтетический ModuleNode (как у главного модуля): сохраняет контекст
                // «тело модуля» (интерфейсный блок/скрипт-операторы), а не плоский список операторов.
                const std::string name = resolver != nullptr ? std::string(resolver->moduleLogicalName(part.index)) : std::string{};
                auto wrapper = std::make_shared<ModuleNode>(part.index, name);
                wrapper->m_body = *part.body;
                out.push_back(std::move(wrapper));
                for (const AstNodePtr& child : *part.body) {
                    collectImportPartRoots(child.get(), out, visited, seen_bodies, resolver);
                }
            }
            return;
        }
    }
    for (const AstNodePtr& child : node->children()) {
        collectImportPartRoots(child.get(), out, visited, seen_bodies, resolver);
    }
}

std::vector<AstNodePtr> collectPostCheckRoots(const std::vector<AstNodePtr>& main_roots, const ModuleResolver* resolver) {
    std::vector<AstNodePtr> roots = main_roots;
    std::unordered_set<const AstNodeBase*> visited;
    std::unordered_set<const void*> seen_bodies;
    for (const AstNodePtr& root : main_roots) {
        collectImportPartRoots(root.get(), roots, visited, seen_bodies, resolver);
    }
    return roots;
}

} // namespace

void reportInternalError(DiagnosticEngine& diag, bool recover, std::string_view what) {
    if (!recover) {
        // Fatal печатает диагностику и бросает FatalError (composition root -> код 1).
        diag.reportFatal(MapperRange{}, "internal compiler error during semantic analysis: {}\n{}", what, utils::backtraceString());
    }
    diag.reportError(trust::semantic::ErrorId::SemanticInternalError, MapperRange{}, what);
}

SemanticPassRunner::SemanticPassRunner(Context& ctx, TypeSystem& registry, bool recoverOnInternalError)
: m_ctx(ctx)
, m_registry(registry)
, m_recoverOnInternalError(recoverOnInternalError)
, m_analysis(std::make_unique<AnalysisContext>(ctx, registry)) {
}

bool SemanticPassRunner::run(std::vector<AstNodePtr>& ast_nodes, bool resetRegistry) {
    // Свежий контекст на каждый запуск (чистая таблица символов и скоуп-стек).
    m_analysis = std::make_unique<AnalysisContext>(m_ctx, m_registry);
    m_crashed = false;

    // Упорядоченный жизненный цикл типов: реестр на каждый запуск сбрасывается к
    // builtin-состоянию, чтобы пользовательские алиасы и функциональные сигнатуры
    // не накапливались между run() (SymbolTable пер-ран; типы должны быть согласованы).
    if (resetRegistry) {
        m_registry.reset();
    }

    // Реестр хуков: порядок в списке = порядок колбэков ядра. Условие подключения объявляет
    // сам хук (`isEnabled`) - раннер условий реализации не содержит.
    NameResolutionPass core(*m_analysis);
    m_activeHooks.clear();
    std::vector<std::unique_ptr<InlineAnalysisHook>> hooks;
    hooks.reserve(7);
    // ContextMacroExpander ПЕРВЫЙ: раскрывает ContextMacro/квалификатор @:: до обработки ядра
    // (обязательная часть семантики, не опциональный анализатор).
    hooks.push_back(std::make_unique<ContextMacroExpander>(*m_analysis));
    hooks.push_back(std::make_unique<LintHook>(*m_analysis));
    // Рекомендации по именованию (off by default; -Wnaming). Отдельный анализатор, не входит в lint.
    hooks.push_back(std::make_unique<NamingHook>(*m_analysis));
    hooks.push_back(std::make_unique<SymbolCollectorHook>(*m_analysis));
    // Нативные (сырые) C++-ссылки: NR1–NR4 (инвалидация @[dependent@]/weak — flow-анализ DependentFlowPass).
    hooks.push_back(std::make_unique<NativeRefHook>(*m_analysis));
    // Гарантия модели памяти (REFType.md §11.11): включён всегда, настраиваются только severity.
    hooks.push_back(std::make_unique<RefCycleHook>(*m_analysis));
    for (auto& hook : hooks) {
        if (!hook->isEnabled()) {
            continue;
        }
        m_activeHooks.push_back(hook->name());
        core.addHook(std::move(hook));
    }

    // captureLastResult: структурное переписывание пары [оператор-выражение E / декларация x:=E;
    // sink с $^] -> обычный код. Неподдержанные обращения `$^` проход сообщает САМ (в момент
    // выявления, здесь известен предыдущий сиблинг) и заменяет лист `$^` на ErrorExpr-заглушку.
    {
        CaptureLastResultContext capture_ctx;
        capture_ctx.ctx = &m_ctx; // AttrPool/diagnostics for the pre-semantic rewrite
        captureLastResult(ast_nodes, capture_ctx);
    }

    // chained comparison: `a < b < c` -> `a < T && T < c` (средний операнд один раз). Выполняется
    // ПОСЛЕ captureLastResult: `$^` уже привязан к своему источнику, а поднятые временные сравнения
    // не разрывают пару «источник → `$^`». Созданные VarDecl проходят обычную семантическую типизацию.
    {
        ChainComparisonContext chain_ctx;
        chain_ctx.ctx = &m_ctx;
        rewriteChainedComparison(ast_nodes, chain_ctx);
    }

    // Дожимаем finalize() даже если ядро бросило исключение на повреждённом AST
    // (allow_semantic_on_errors): собранные к этому моменту символы не теряются.
    // Политика ICE: CLI - Fatal + backtrace (report бросает FatalError), LSP - Error и
    // продолжение, чтобы отдать накопленные символы/диагностики.
    bool crashed = false;
    try {
        core.run(ast_nodes);
    } catch (const FatalError&) {
        throw; // Fatal уже выведен единой моделью диагностики ([diag.single-model]); не переклассифицируем
    } catch (const ice::InternalCompilerError& error) {
        // ICE уже опубликован владельцем ([diag.single-model]). CLI-политика — прервать прогон ([diag.ice-and-recovery]),
        // LSP — зафиксировать частичный результат и продолжить.
        if (!m_recoverOnInternalError) {
            throw;
        }
        if (!error.published()) {
            m_ctx.diag().reportError(trust::semantic::ErrorId::SemanticInternal, MapperRange{});
        }
        crashed = true;
    } catch (const std::exception& e) {
        reportInternalError(m_ctx.diag(), m_recoverOnInternalError, e.what());
        crashed = true;
    } catch (...) {
        reportInternalError(m_ctx.diag(), m_recoverOnInternalError, "unknown exception");
        crashed = true;
    }
    if (!crashed) {
        // Решения о неявных конверсиях фиксируются на узле ДО lowering/кодогена:
        // эмиттеры печатают приведение по CallResolution::argumentCasts, не пересчитывая его из сигнатуры.
        materializeArgCasts(ast_nodes, m_ctx);
    }
    core.finalize();

    // Функциональные атрибуты: вывод (`manual=false`) и проверка ручных против транзитивных
    // эффектов тела. Требует материализованных типов/вызовов, поэтому выполняется ПОСЛЕ finalize
    // хуков и ДО verifyTypedAst. На повреждённом AST (ICE/recover) И на AST с семантическими
    // ошибками представление недостоверно — как и verifyTypedAst, проход не запускается.
    if (!crashed && !m_analysis->hasErrors()) {
        // Единый граф вызовов строит function_attrs; stack-check — его потребитель (та же фаза).
        const AstCallGraph graph = inferAndValidateFunctionAttrs(*m_analysis, ast_nodes);
        inferStackCheck(*m_analysis, graph);
    }

    // Согласованность модели семантики с типизированным AST проверяется только на УСПЕШНОМ
    // прогоне: в LSP (recover=true) частичный AST даёт законные «дыры» в фактах, это не ICE.
    if (!crashed && !m_analysis->hasErrors()) {
        if (const auto violation = verifyTypedAst(m_registry, ast_nodes)) {
            reportInternalError(m_ctx.diag(), m_recoverOnInternalError, *violation);
        }
    }

    // Контекстные/представимые проверки ([diag.layer-matches-check]/[ice.only-unreachable]): пользовательски-выразимые условия
    // диагностирует анализатор ДО HIR/кодогена; кодоген — не валидатор.
    if (!crashed && !m_analysis->hasErrors()) {
        const std::vector<AstNodePtr> check_roots = collectPostCheckRoots(ast_nodes, m_ctx.moduleResolver());
        checkRepresentationConstraints(m_ctx, check_roots);
        reportUnhandledAttributes(m_ctx, check_roots);
        reportThrowNotException(m_ctx, check_roots);
        reportIndexTypeWarnings(m_ctx, check_roots);
    }

    // HIR и flow-анализы выполняет `Pipeline` (фазы: semantic → buildHir → verify → flow).
    // Runner завершает семантику: AST остаётся неизменяемой (кроме ErrorExpr-recovery), факты
    // материализованы в полях узлов; после ICE представление недостоверно и HIR не строится.
    m_crashed = crashed;
    return !crashed && !m_analysis->hasErrors();
}

std::unique_ptr<AnalysisContext> SemanticPassRunner::takeAnalysis() {
    return std::move(m_analysis);
}

} // namespace trust
