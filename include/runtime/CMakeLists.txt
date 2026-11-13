# include/runtime/CMakeLists.txt
# C++20 module infrastructure (trust.runtime module)

# Runtime-заголовки: `runtime/trust/` — намеренно публикуемый ABI-каталог
# (include/trust/*.hpp в пакете), поэтому он в PUBLIC_DIRS, а не в INTERNAL_DIRS.
# `runtime/torch/` — compiler-side torch-адаптер (`TorchTensor`), в пакет не входит и
# другими компонентами не включается (internal-зона). Rational/BigInteger — header-only в
# stdlib (`stdlib/builtin/*.hpp`), TU рантайма они больше не содержат. Компилируемая
# реализация tensor собирается в плагин tensor_cpu; её TU помечается явно.
trust_component(runtime
    INTERFACE
    INTERNAL_DIRS torch
    PUBLIC_DIRS trust
    LINK_PUBLIC trust_include_dirs
)

trust_claim_sources(runtime/tensor.cpp)

# Сборочные цели trust-runtime (две формы) и плагина tensor_cpu — в cmake/runtime_targets.cmake:
# манифест компонента остаётся декларативным (trust_component + claim sources).
include(runtime_targets)