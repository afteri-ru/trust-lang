#include "diag/registry.hpp"

#include "diag/base_diags.hpp"
#include "utils/error.hpp"

#include <mutex>
#include <vector>

namespace trust {

namespace {
std::mutex g_registry_mutex;
/// Реестр заморожен после первого применения (E9: процессный глобал допустим только как
/// неизменяемый). Регистрация — исключительно static-init компиляционных единиц.
bool g_registry_frozen = false;
std::vector<std::function<void(Options&)>>& callbacks() {
    static std::vector<std::function<void(Options&)>> v;
    return v;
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

    std::lock_guard<std::mutex> lock(g_registry_mutex);
    g_registry_frozen = true;
    for (const auto& fn : callbacks()) {
        fn(opts);
    }
}

} // namespace trust
