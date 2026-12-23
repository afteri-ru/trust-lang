#ifndef ANALYZED_HIR_FIXTURE_HPP
#define ANALYZED_HIR_FIXTURE_HPP
// Fixture «источник → SemanticModel + HIR» для unit-тестов зон, которым нужны РАЗРЕШЁННЫЕ
// сигнатуры на узлах HIR. Строит реальный конвейер (ParseAST + Semantic + LowerHir), а не
// собранные вручную узлы: `functionSignatureOf` работает на HIR-клоне только через
// материализованные аннотации (`TypeResolution::resolveTypeRef`), поэтому ручные узлы дали бы
// ICE зоны, а не проверку её контракта.
//
// Владение: `SemanticModel` держит `shared_ptr` на реестр типов прогона, поэтому факты модели
// (`functionSignatureOf`, `DeclId`) валидны и после разрушения `Pipeline`; тексты узлов держит
// пул строк прогона, который результат удерживает вместе с HIR.
#include "ast/ast_nodes.hpp"
#include "ast/owned_walk.hpp"
#include "ir/hir_module.hpp"
#include "pipeline/pipeline.hpp"
#include "semantic/semantic_model.hpp"
#include "session/context.hpp"
#include "utils/error.hpp"
#include "utils/utils.hpp"

#include <cstddef>
#include <optional>
#include <ostream>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace trust {

class AnalyzedHir {
  public:
    explicit AnalyzedHir(std::string_view source, std::string_view fileName = "test.src")
    : m_prev_err(setErrs(&m_errs)) {
        const MapperFile file = m_ctx.source().addSource(std::string(fileName), std::string(source), true);
        PipelineOpts opts;
        Pipeline pipeline(m_ctx, opts);
        m_result.emplace(pipeline.run(RunRequest::analysis(), file));
    }

    ~AnalyzedHir() { setErrs(m_prev_err); }
    AnalyzedHir(const AnalyzedHir&) = delete;
    AnalyzedHir& operator=(const AnalyzedHir&) = delete;

    [[nodiscard]] bool valid() const noexcept { return m_result.has_value() && m_result->isValid(); }
    [[nodiscard]] std::size_t errorCount() const { return m_ctx.diag().errorCount(); }
    [[nodiscard]] std::string diagnostics() const { return m_errs.str(); }

    [[nodiscard]] const HirModule& hir() const {
        EXPECT(m_result.has_value() && m_result->hirNodes.has_value() && "the analysis run must build HIR");
        return *m_result->hirNodes;
    }

    [[nodiscard]] const SemanticModel& semantics() const {
        EXPECT(m_result.has_value() && m_result->semantics.has_value() && "the analysis run must produce the semantic model");
        return *m_result->semantics;
    }

    /// Контекст прогона: владельцы атрибутов/опций/диагностики для зон стадии в тестах.
    [[nodiscard]] Context& context() noexcept { return m_ctx; }

    /// Все FuncDecl HIR с данным trust-именем в детерминированном порядке обхода ([determinism.reproducibility]).
    [[nodiscard]] std::vector<const FuncDecl*> functions(std::string_view name) const {
        std::vector<const FuncDecl*> found;
        walkOwnedRoots(hir().nodes(), [&](const AstNodeBase& node) {
            if (node.is<FuncDecl>() && node.as<FuncDecl>()->text() == name) {
                found.push_back(node.as<FuncDecl>());
            }
        });
        return found;
    }

    /// Единственная функция с данным именем (прототип и определение — разные узлы).
    [[nodiscard]] const FuncDecl& function(std::string_view name) const {
        const std::vector<const FuncDecl*> found = functions(name);
        EXPECT(found.size() == 1 && "the fixture source must declare exactly one such function");
        return *found.front();
    }

    /// FuncDecl-узлы лямбд в порядке обхода.
    [[nodiscard]] std::vector<const FuncDecl*> lambdas() const {
        std::vector<const FuncDecl*> found;
        walkOwnedRoots(hir().nodes(), [&](const AstNodeBase& node) {
            if (node.is<FuncDecl>() && node.as<FuncDecl>()->isLambda()) {
                found.push_back(node.as<FuncDecl>());
            }
        });
        return found;
    }

  private:
    std::ostringstream m_errs;
    std::ostream* m_prev_err = nullptr;
    Context m_ctx;
    std::optional<PipelineResult> m_result;
};

} // namespace trust
#endif // ANALYZED_HIR_FIXTURE_HPP