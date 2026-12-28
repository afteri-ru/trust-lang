#include "pipeline/modules/diag.hpp"
#include "pipeline/pipeline.hpp"
#include "pipeline/backend/backend_plugin.hpp"
#include "pipeline/run/phases.hpp"
#include "pipeline/run/target_options.hpp"
#include "pipeline/dsl/dsl.hpp"
#include "module_loader/module_loader.hpp"
#include "semantic/analysis_api.hpp"
#include "session/context.hpp"
#include "target/target.hpp"
#include "target/cpp_standard.hpp"
#include "types/registry/builtin_callables.hpp"
#include "types/type_read.hpp"
#include "types/type_system.hpp"
#include "trust/version.h"
#include "utils/error.hpp"
#include "utils/ice.hpp"
#include "utils/string_interner.hpp"
#include "verify/verify.hpp"

#include <format>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace trust {

/// Контекст ICE-диагностики прогона: описание строится ЛЕНИВО в момент внутренней ошибки из
/// владельцев фактов (Pipeline/ModuleLoader/TargetContract) — второй модели фактов не создаётся.
class PipelineIceContext final : public ice::ContextProvider {
  public:
    explicit PipelineIceContext(const Pipeline& pipeline)
    : m_pipeline(pipeline) {}

    [[nodiscard]] std::string describe() const override {
        const Pipeline& p = m_pipeline;
        std::string module = (p.m_current_module.isValid() && p.loader().isLoaded(p.m_current_module))
                                 ? std::string(p.loader().moduleLogicalName(p.m_current_module))
                                 : std::string("<none>");
        const TargetInfo& target = p.m_target->targetInfo();
        return std::format("phase:   {}\nmodule:  {}\ninput:   {}\ntarget:  {} (c++{})\nversion: {}", phaseName(p.m_current_phase), module, p.m_opts.input_file,
                           target.triple.empty() ? "host" : target.triple, target.cpp_standard, TRUST_VERSION);
    }

    /// [diag.single-model]/[diag.ice-and-recovery]: ICE принадлежит единой модели диагностики. CLI — Fatal (прерывает прогон),
    /// LSP (recover) — Error и продолжение с частичным результатом.
    [[nodiscard]] bool publishIce(std::string_view text) const override {
        const Pipeline& p = m_pipeline;
        if (p.m_opts.allow_semantic_on_errors) {
            p.m_ctx.diag().reportError(pipeline::ErrorId::InternalError, MapperRange{}, text);
        } else {
            p.m_ctx.diag().reportFatal(MapperRange{}, "{}", text);
        }
        return true;
    }

  private:
    const Pipeline& m_pipeline;
};

// Документирующие комментарии к объявлениям привязываются ГРАММАТИКОЙ к терму-идентификатора
// (term->m_docs, см. include/syntax/grammar/parser.y.in: attachLeadingDoc/attachTrailingDoc) и переносятся
// в узел объявления TermToAstConverter::convert → AstNodeBase::documentation. SymbolCollectorHook
// читает их в finalize. Отдельный AST-обход (moduleDocMap/attachDocumentation) не требуется.
// Prelude-файлы читаются из пакета ресурсов `share/trust/stdlib.trust`
// (package::readResourcePackageEntry). Локального встраивания здесь НЕТ: иначе
// содержимое дублировалось бы с провайдером и с LSP (src/lsp/catalog/builtin_catalog.cpp использует
// тот же аксессор).

Pipeline::Pipeline(Context& ctx, const PipelineOpts& opts, const backend::BackendRegistry* registry)
: m_ctx(ctx)
, m_stringsScope(ctx.strings())
, m_opts(opts)
, m_registry(registry != nullptr ? *registry : backend::backendRegistry()) {
    m_ctx.diag().setMinSeverity(opts.quiet ? Severity::Error : Severity::Remark);
    // Pipeline владеет ModuleLoader и TypeSystem и внедряет их в Context
    // (невладеющие указатели), чтобы diag не зависел от module_loader и types.
    m_loader = std::make_unique<ModuleLoader>(m_ctx);
    m_ctx.setModuleResolver(m_loader.get());
    m_types = std::make_shared<TypeSystem>(m_ctx.diag(), m_ctx.opts());
    m_ctx.setTypes(m_types.get());
    // Целевой контракт прогона (целевые C++-факты вне языковой модели): владеет Pipeline, порт — Context.
    // Значения считаются ОДИН раз здесь и хранятся у владельца контракта ([target.facts-owner]/[toolchain.outside-pipeline]).
    m_target = std::make_unique<TargetContract>(targetInfoFromOptions(m_opts));
    m_ctx.setTarget(m_target.get());
    // ICE-контекст прогона: провайдер читает фазу/модуль/target лениво в момент ошибки.
    m_ice_provider = std::make_unique<PipelineIceContext>(*this);
    m_ice_scope = std::make_unique<ice::ScopedContextProvider>(m_ice_provider.get());
    seedIntrinsicCppFacts();
}

void Pipeline::seedIntrinsicCppFacts() {
    // Seed целевых C++-фактов встроенных интринсиков (C++-имя/include) из статической таблицы
    // компонента `target` — единственный источник целевых фактов этих типов ([fact.owner]/[target.facts-owner]). Привязка
    // «trust-имя → TypeId» — здесь (таблица `target` знает только имена).
    const TypeReadModel types = m_ctx.readTypes();
    for (const BuiltinCppSeedEntry& entry : builtinCppSeed()) {
        const std::optional<TypeId> id = types.findType(entry.name);
        if (!id.has_value()) {
            reportInternalError(m_ctx.diag(), m_opts.allow_semantic_on_errors,
                                std::format("builtin C++ seed entry '{}' is not registered in the core type system", entry.name));
            continue;
        }
        m_target->typeCppFacts().seed(types.store().cppFactsKeyOf(types.store().desugaredTypeId(*id)), cppTypeFactsFromSeed(entry));
    }
    // Seed целевых фактов вида ссылки (C++-имя шаблона обёртки и include).
    seedBuiltinRefCppFacts(m_target->typeCppFacts());
    // [call.single-entity-and-axes]: целевое C++-имя программных core-методов `shape` (`:Tensor`/`:SparseTensor`).
    m_target->declCppFacts().setCppName(builtinTensorShapeDeclId(/*sparse=*/false), "shape");
    m_target->declCppFacts().setCppName(builtinTensorShapeDeclId(/*sparse=*/true), "shape");
    // [call.single-entity-and-axes]: целевое C++-имя встроенных tensor-методов (идентичность — каталог `types`).
    for (const std::string_view name : builtinTensorMethodNames()) {
        m_target->declCppFacts().setCppName(builtinTensorMethodDeclId(name), std::string(name));
    }
    // Обычная целевая функция `std::format` (выбирается формат-вызовом как обычный callee).
    // Под C++11..17 `std::format` отсутствует — то же синтетическое объявление связывается с
    // trust-реализацией `trust::format` (companion-заголовок), поэтому имя/include выбираются
    // по целевому стандарту ([target.facts-owner]).
    const std::optional<CppStandard> targetStd = m_target->cppStandardLevel();
    if (targetStd.has_value() && cppStandardAtLeast(*targetStd, CppStandard::Cpp20)) {
        m_target->declCppFacts().setCppName(builtinStdFormatDeclId(), "std::format");
        m_target->declCppFacts().setRequiredIncludes(builtinStdFormatDeclId(), {"#include <format>"});
    } else {
        m_target->declCppFacts().setCppName(builtinStdFormatDeclId(), "trust::format");
        m_target->declCppFacts().setRequiredIncludes(builtinStdFormatDeclId(), {"#include \"stdlib/builtin/format.hpp\""});
    }
}

Pipeline::~Pipeline() = default;

const TargetContract& Pipeline::targetContract() const noexcept {
    return *m_target;
}

void Pipeline::loadDslMacros() {
    trust::loadDslMacros(m_ctx, m_opts);
}

std::vector<std::string> Pipeline::effectiveKeywords() {
    return trust::effectiveKeywords(m_ctx, m_opts);
}

PipelineResult Pipeline::run(const RunRequest& req, MapperFile inputFile) {
    // Per-run владельцы (TargetContract, SourceMapWriter, ModuleLoader) создаются конструктором
    // и не сбрасываются вместе с TypeSystem; второй прогон того же Pipeline дал бы устаревшие
    // целевые факты и повторные source-map записи. Новый прогон — новый Pipeline/Context.
    EXPECT(!m_hasRun && "Pipeline is single-compilation: create a new Pipeline for another run");
    m_hasRun = true;
    // Бэкенды кодируют уже разрешённые имена/типы: без семантики они бессмысленны.
    EXPECT((!req.smt || hasStep(req.steps, FrontendSteps::Semantic)) && "SMT backend requires the Semantic step");
    EXPECT((!req.cpp || hasStep(req.steps, FrontendSteps::Semantic)) && "C++ backend requires the Semantic step");
    EXPECT((!req.llvm || hasStep(req.steps, FrontendSteps::Semantic)) && "LLVM backend requires the Semantic step");
    EXPECT((!verify::verifyModeFromOptions(m_ctx.opts()).has_value() || hasStep(req.steps, FrontendSteps::Semantic)) &&
           "verify gate requires the Semantic step");
    EXPECT((!m_opts.noop_backend || hasStep(req.steps, FrontendSteps::Semantic)) && "noop backend requires the Semantic step");
    // Все тексты AST/HIR/символов этой компиляции интернируются в пул строк Context
    // (per-compilation), а не в процессный interner: память освобождается вместе с Context/результатом.
    // Активный пул установлен на всё время жизни Pipeline (см. m_stringsScope).
    // Runner живёт до конца прогона, чтобы разрешённая семантикой таблица символов (TypeId) была
    // доступна кодогенерации (проброс в CppTranspiler).
    SemanticPassRunner runner(m_ctx, *m_types, m_opts.allow_semantic_on_errors);
    PhaseRun run;
    run.req = req;
    // Единственная точка прогона: фазы исполняются декларативной таблицей PIPELINE_PHASE_LIST
    // (см. pipeline/run/phases.hpp); гейты остановки — внутри фаз (PhaseRun::stopped).
    runPhases(runner, inputFile, run);
    PipelineResult result = std::move(run.result);
    // Результат разделяет владение пулом строк: AST/HIR/SymbolIndex остаются валидны
    // после разрушения Context.
    result.strings = m_ctx.stringsPool();
    return result;
}

} // namespace trust
