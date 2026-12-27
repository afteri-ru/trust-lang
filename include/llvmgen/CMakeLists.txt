# include/llvmgen/CMakeLists.txt
# Native LLVM backend — runtime PLUGIN libtrust-llvm.so (dlopen). The component is header-only
# (public API llvmgen.hpp/diag.hpp); its implementation ships as the plugin. The plugin links
# LLVM + clang-cpp (external) but NOT project static libraries: those symbols resolve from the host.
# Built only with TRUST_BUILD_LLVM_BACKEND.
set(LLVMGEN_SOURCES
    impl/codegen.cpp
    impl/mangle_service.cpp
    impl/llvm_bridge.cpp
    impl/object_emit.cpp)

trust_component(llvmgen
    INTERFACE
    PUBLIC_HEADERS llvmgen.hpp diag.hpp representation_ops.hpp
    INTERNAL_DIRS impl
    LINK_PUBLIC ir_lib analysis_lib diag_lib
)

include(backend_targets)

set(_llvmgen_abs_sources "")
foreach(_s IN LISTS LLVMGEN_SOURCES)
    list(APPEND _llvmgen_abs_sources "${TRUST_SRC_DIR}/llvmgen/${_s}")
    trust_claim_sources("llvmgen/${_s}")
endforeach()

trust_claim_sources(backend_plugins/llvm_plugin.cpp)

if(TRUST_BUILD_LLVM_BACKEND)
    trust_add_backend_plugin(trust_backend_llvm
        OUTPUT_NAME llvm
        COMPONENT llvmgen
        SOURCES
            ${TRUST_SRC_DIR}/backend_plugins/llvm_plugin.cpp
            ${_llvmgen_abs_sources}
        INCLUDE ${CMAKE_BINARY_DIR}/syntax
        SYSTEM_INCLUDE ${LLVM_INCLUDE_DIRS}
        LINK LLVM clang-cpp
        HOST trustc
    )
    add_dependencies(trust_backend_llvm gen_syntax_parsers)
else()
    # Stale plugin from a previous ON configuration: remove it so the runtime plugin discovery
    # matches this (OFF) build — the LLVM backend must be unavailable here.
    trust_disable_backend_plugin(llvm)
endif()
