// Стадия `Optimize`: оркестрация зон (binding → eligibility/declaration → usage → eligibility/usage →
// decision → materialize). Зоны решений не содержат — только вызов и запись ([pipeline.declarative]).

#include "optimize/stage.hpp"

#include "attrs/attr_pool.hpp"
#include "diag/diag.hpp"
#include "diag/flag_ids.hpp"
#include "diag/options.hpp"
#include "diag/registry.hpp"
#include "optimize/analysis/binding.hpp"
#include "optimize/analysis/decision.hpp"
#include "optimize/analysis/diag.hpp"
#include "optimize/analysis/eligibility.hpp"
#include "optimize/analysis/materialize.hpp"
#include "optimize/analysis/usage.hpp"
#include "semantic/semantic_model.hpp"
#include "utils/error.hpp"

#include <cstddef>
#include <optional>
#include <string_view>
#include <unordered_set>

namespace trust::optimize {

namespace {

// Регистрация диагностик/флагов компонента на static-init. Живёт в ЭТОМ TU (а не в отдельном):
// статический объект в статической библиотеке без внешних ссылок линкер может не подтянуть.
struct OptimizeDiagnosticsRegistrar {
    OptimizeDiagnosticsRegistrar() {
        registerDiagnostics([](Options& opts) {
            OPTIMIZE_DIAG_LIST(OPTIMIZE_DG_ADD_OPT)
            OPTIMIZE_FLAG_LIST(OPTIMIZE_FL_ADD_OPT)
            opts.setFlagValidator(FlagKind::ArgTypeLimit, [](std::string_view v) { return isValidReprLimitName(v); });
        });
    }
};

const OptimizeDiagnosticsRegistrar g_optimize_diag_registrar;

} // namespace

representation::RepresentationTable buildRepresentations(const OptimizeInputs& inputs) {
    // Порт канонизатора набора и модель — ОДИН реестр: иначе TypeId интернированного набора
    // считались бы по чужому реестру ([fact.lazy-projection]/[fact.owner]). Проверка — в точке входа стадии.
    EXPECT(&inputs.closures.readTypes() == &inputs.semantics.typeSystem().read() && "the union-closure port must use the semantic model's registry");
    const std::optional<std::string_view> limitName = inputs.options.flagValueByName(diag::flag_id::kArgTypeLimit);
    EXPECT(limitName.has_value() && "arg-type-limit must be registered with its default value");
    const ReprLimit limit = parseReprLimit(*limitName);

    FunctionBinding binding = collectBinding(inputs.hir, inputs.semantics);
    for (std::size_t index = 0; index < binding.size(); ++index) {
        admitDeclaration(binding.at(index), inputs.attrs, inputs.publishedDecls, inputs.diag, inputs.options);
    }
    // Факты использования собираются ДО политики по ним (сайты видны только после обхода).
    const std::unordered_set<const AstNodeBase*> referencedDecls = collectUsage(inputs.hir, binding);

    // Решение и материализация — один проход: параллельный контейнер решений не нужен.
    representation::RepresentationTable representations;
    for (std::size_t index = 0; index < binding.size(); ++index) {
        FunctionGroup& group = binding.at(index);
        admitUsage(group, referencedDecls, inputs.diag, inputs.options);
        if (!group.isAdmitted() || group.candidatePositions().empty()) {
            continue;
        }
        FunctionDecision decision = decideRepresentation(inputs.closures, group, hotnessOf(group, inputs.hotness), inputs.diag, inputs.options, limit);
        materializeGroup(group, decision, representations);
    }
    return representations;
}

} // namespace trust::optimize
