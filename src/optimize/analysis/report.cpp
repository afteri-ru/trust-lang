// Зона «диагностика представления»: единственная реализация точек эмиссии. Заголовки зон
// (`eligibility`/`decision`) видят только объявления, поэтому `diag`/`<format>` не входят в интерфейсы.
#include "optimize/analysis/report.hpp"

#include "diag/diag.hpp"
#include "diag/options.hpp"
#include "optimize/analysis/diag.hpp"
#include "utils/error.hpp"

#include <format>
#include <string>

namespace trust::optimize {

namespace {

/// Эмиссия диагностики, если она не подавлена (`Ignore`). Незарегистрированная диагностика —
/// нарушение проводки регистратора (не тихий пропуск): `EXPECT`.
void reportIfEnabled(DiagnosticEngine& diag, const Options& options, DiagId id, MapperRange range, std::string message) {
    EXPECT(options.isRegistered(id) && "optimize diagnostics must be registered before the stage runs");
    const Severity sev = options.get(id);
    if (sev == Severity::Ignore) {
        return;
    }
    diag.report(sev, range, id, "{}", message);
}

} // namespace

void reportWidenAudit(DiagnosticEngine& diag, const Options& options, MapperRange range, ReprLevel level, std::string_view why) {
    if (level == ReprLevel::Concrete) {
        return;
    }
    reportIfEnabled(diag, options, DiagId::ArgTypeWiden, range, std::format("representation is '{}' (arg-type-widen): {}", reprLevelDisplay(level), why));
}

bool reportRepresentation(DiagnosticEngine& diag, const Options& options, MapperRange range, ReprLimit limit, ReprLevel level, std::string_view why) {
    if (level == ReprLevel::Concrete) {
        return false;
    }
    reportWidenAudit(diag, options, range, level, why);
    if (!exceeds(level, limit)) {
        return false;
    }
    reportIfEnabled(
        diag, options, DiagId::ArgTypeLimit, range,
        std::format("representation is '{}' ({}), but arg-type-limit is '{}': {}", reprLevelDisplay(level), reprLevelTag(level), reprLevelName(limit.level()), why));
    return true;
}

void reportWideArgument(DiagnosticEngine& diag, const Options& options, MapperRange range, std::string_view argumentTypeName) {
    reportIfEnabled(diag, options, DiagId::WideArg, range,
                    std::format("argument type '{}' is wider than concrete and prevents deriving a single concrete parameter type", argumentTypeName));
}

} // namespace trust::optimize