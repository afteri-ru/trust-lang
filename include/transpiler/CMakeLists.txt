# include/transpiler/CMakeLists.txt
# C++ transpiler — the runtime backend PLUGIN libtrust-cpp.so (dlopen). The component is header-only
# (INTERFACE); the implementation ships as the plugin (whose TUs are the transpiler sources). The
# plugin does NOT link project static libraries (project symbols resolve from the host).
# See .tasklog/1797355441200.md and cmake/backend_targets.cmake.

set(TRANSPILER_SOURCES
    driver/transpiler.cpp
    emit/emit_ctx.cpp emit/decl_emit.cpp emit/type_decl_emit.cpp emit/decl_var_emit.cpp
    emit/decl_func_emit.cpp emit/stmt_emit.cpp emit/stmt_control_emit.cpp
    emit/destructure_emit.cpp emit/expr_emit.cpp emit/type_check_emit.cpp emit/expr_arith_emit.cpp
    emit/expr_call_emit.cpp emit/expr_stackcheck_emit.cpp emit/expr_literal_emit.cpp
    emit/expr_container_emit.cpp emit/member_emit.cpp emit/ref_emit.cpp emit/contract_emit.cpp
    type/type_include_collector.cpp type/type_name_resolver.cpp type/cpp_type_renderer.cpp
    type/type_cpp_facts_view.cpp
    module/module_emit.cpp)

# Header-only component; the sources belong to the plugin target below.
trust_component(transpiler
    INTERFACE
    PUBLIC_DIRS emit type
    INTERNAL_DIRS driver module
    PUBLIC_HEADERS transpiler.hpp
    LINK_PUBLIC analysis_lib ir_lib sourcemap_lib target_lib session_lib representation_lib trust_contract_include_dirs
)

# -- Backend plugin: C++ generator (libtrust-cpp.so) --
include(backend_targets)

set(_transpiler_abs_sources "")
foreach(_s IN LISTS TRANSPILER_SOURCES)
    list(APPEND _transpiler_abs_sources "${TRUST_SRC_DIR}/transpiler/${_s}")
    trust_claim_sources("transpiler/${_s}")
endforeach()

trust_claim_sources(backend_plugins/cpp_plugin.cpp)

trust_add_backend_plugin(trust_backend_cpp
    OUTPUT_NAME cpp
    COMPONENT transpiler
    SOURCES
        ${TRUST_SRC_DIR}/backend_plugins/cpp_plugin.cpp
        ${_transpiler_abs_sources}
    INCLUDE ${CMAKE_BINARY_DIR}/syntax
    HOST trustc
)
add_dependencies(trust_backend_cpp gen_syntax_parsers)

# Полнота switch по kind в драйвере кодогена (см. ast/kind_dispatch.hpp).
set_source_files_properties(
    ${TRUST_SRC_DIR}/transpiler/driver/transpiler.cpp
    PROPERTIES COMPILE_OPTIONS "-Wswitch-enum"
)
