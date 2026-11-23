# include/runtime/CMakeLists.txt
# C++20 module infrastructure (trust.runtime module)

# Runtime-заголовки: `runtime/trust/` — намеренно публикуемый ABI-каталог
# (include/trust/*.hpp в пакете), поэтому он в PUBLIC_DIRS, а не в INTERNAL_DIRS.
# `runtime/torch/` — compiler-side torch-адаптер (`TorchTensor`), в пакет не входит и
# другими компонентами не включается (internal-зона). Rational/BigInteger — header-only в
# stdlib (`stdlib/builtin/*.hpp`), TU рантайма они больше не содержат. Компилируемая
# Реализация tensor собирается в always-built плагин tensor (libtrust_tensor.so); её TU помечается явно.
trust_component(runtime
    INTERFACE
    INTERNAL_DIRS torch backends
    PUBLIC_DIRS trust
    LINK_PUBLIC trust_include_dirs
)

# Loader TU (front ABI, no torch) and the backend plugin TU (libtorch impl of the plugin ABI).
trust_claim_sources(runtime/tensor.cpp)
trust_claim_sources(runtime/backends/torch.cpp)
# Coroutine executor engine (trust::AsyncPool on std::execution/stdexec), compiled into trust-runtime.
trust_claim_sources(runtime/thread_pool_engine.cpp)

# Сборочные цели trust-runtime (две формы) и плагина tensor — в cmake/runtime_targets.cmake:
# манифест компонента остаётся декларативным (trust_component + claim sources).
include(runtime_targets)