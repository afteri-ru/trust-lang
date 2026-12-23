# include/runtime/CMakeLists.txt
# C++20 module infrastructure (trust.runtime module)

# Runtime-заголовки: `runtime/trust/` — намеренно публикуемый ABI-каталог
# (include/trust/*.hpp в пакете), поэтому он в PUBLIC_DIRS, а не в INTERNAL_DIRS.
# `runtime/torch/` — compiler-side torch-адаптер (`TorchTensor`), в пакет не входит и
# другими компонентами не включается (internal-зона). Rational/BigInteger — header-only в
# stdlib (`stdlib/builtin/*.hpp`), TU рантайма они больше не содержат. Компилируемая
# Реализация tensor собирается в always-built плагин tensor (libtrust_tensor.so); её TU помечается явно.
trust_component(runtime
    ROOT_TU
    INTERFACE
    # `trust/` — заголовки контракта представления ([representation.versioned-with-compiler]). Публикуются НЕ через компонент, а через
    # контрактный корень (trust_contract_include_dirs: include/runtime ⇒ единый спелл `trust/…`),
    # поэтому каталог INTERNAL для компонентной границы: `runtime/trust/…` недоступен.
    INTERNAL_DIRS torch providers llvm trust
    LINK_PUBLIC trust_contract_include_dirs
)

# Loader TU (front ABI, no torch) and the backend plugin TU (libtorch impl of the plugin ABI).
trust_claim_sources(runtime/tensor.cpp)
trust_claim_sources(runtime/providers/torch.cpp)
# Coroutine executor engine (trust::AsyncPool on std::execution/stdexec), compiled into trust-runtime.
trust_claim_sources(runtime/thread_pool_engine.cpp)
# LLVM-backend runtime ABI shims (C++ ABI archive linked into programs emitted by the LLVM backend).
# Claimed unconditionally (verify_sources); the archive is built only with the backend enabled.
trust_claim_sources(runtime/llvm/runtime_print.cpp)
if(TRUST_BUILD_LLVM_BACKEND)
    add_library(trust_llvm_rt STATIC ${TRUST_SRC_DIR}/runtime/llvm/runtime_print.cpp)
    set_target_properties(trust_llvm_rt PROPERTIES ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})
    add_dependencies(trustc trust_llvm_rt)
endif()

# Сборочные цели trust-runtime (две формы) и плагина tensor — в cmake/runtime_targets.cmake:
# манифест компонента остаётся декларативным (trust_component + claim sources).
include(runtime_targets)