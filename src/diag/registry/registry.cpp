#include "diag/registry.hpp"

#include "diag/base_diags.hpp"
#include "diag/diag_set.hpp"
#include "utils/error.hpp"

#include <mutex>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace trust {

namespace {
std::mutex g_registry_mutex;
/// Реестр заморожен после первого применения ([pipeline.process-owner]: процессный глобал допустим только как
/// неизменяемый). Регистрация — исключительно static-init компиляционных единиц.
bool g_registry_frozen = false;
std::vector<std::function<void(Options&)>>& callbacks() {
    static std::vector<std::function<void(Options&)>> v;
    return v;
}

/// Реестр error-таблиц компонент: УКАЗАТЕЛИ на статические массивы (`ErrorDesc`), не копии.
/// Мьютекс — внутри реестра (function-local): static-init регистрация не должна зависеть от
/// порядка конструирования namespace-глобальных объектов (иначе lock до construction — UB).
struct ErrorTableRegistry {
    std::mutex mutex;
    std::vector<std::pair<std::string, ErrorTable>> tables;
};

ErrorTableRegistry& errorTableRegistry() {
    static ErrorTableRegistry registry;
    return registry;
}
} // namespace

void registerDiagnostics(const std::function<void(Options&)>& fn) {
    std::lock_guard<std::mutex> lock(g_registry_mutex);
    EXPECT(!g_registry_frozen && "registerDiagnostics: the diagnostics registry is frozen after the first apply; registration is static-init only");
    callbacks().push_back(fn);
}

void applyRegisteredDiagnostics(Options& opts) {
    // Базовые (diag-владение) диагностики: Deprecated и ParseError (общая, используется и
    // transpiler, и types). Остальные диагностики/флаги регистрируют сами компоненты.
    opts.add(diag::DiagId::Deprecated);
    opts.add(diag::DiagId::ParseError);
    opts.add(diag::DiagId::StackCheckFnSymbol);
    opts.add(diag::DiagId::NoSigil);

    std::lock_guard<std::mutex> lock(g_registry_mutex);
    g_registry_frozen = true;
    for (const auto& fn : callbacks()) {
        fn(opts);
    }
}

bool registerErrorTable(std::string_view component, ErrorTable table) {
    ErrorTableRegistry& registry = errorTableRegistry();
    std::lock_guard<std::mutex> lock(registry.mutex);
    registry.tables.emplace_back(std::string(component), table);
    return true;
}

void forEachErrorTable(const std::function<void(std::string_view, ErrorTable)>& fn) {
    ErrorTableRegistry& registry = errorTableRegistry();
    std::lock_guard<std::mutex> lock(registry.mutex);
    for (const auto& e : registry.tables) {
        fn(e.first, e.second);
    }
}

} // namespace trust
