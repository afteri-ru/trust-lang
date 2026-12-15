#pragma once

// Host-side loading of runtime backend plugins (dlopen) — PUBLIC API.
// Ordering: must run before the first `Context` (see backend_plugin.hpp). Concrete hosts:
// trustc, trust-lsp, trust-playground (and the unit test binary).

namespace trust::backend {

/// Discovers and dlopens every available backend plugin into the process registry.
/// Absent plugin files are skipped (the backend is unavailable); a present-but-invalid
/// plugin is reported on stderr and recorded as unavailable.
void loadBackendPlugins();

/// RAII-точка bootstrap: загружает плагины в конструкторе до создания первого `Context`.
class BackendBootstrap {
  public:
    BackendBootstrap() { loadBackendPlugins(); }
    BackendBootstrap(const BackendBootstrap&) = delete;
    BackendBootstrap& operator=(const BackendBootstrap&) = delete;
};

} // namespace trust::backend
