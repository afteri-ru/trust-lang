# include/solver/CMakeLists.txt
# SMT backend — runtime PLUGIN libtrust-smt.so (dlopen). Component header-only (public API: smt_ast,
# smt_printer, solver, trust_to_smt); implementation ships as the plugin (PIC; project static libs NOT
# linked — symbols resolve from the host). Built only with TRUST_BUILD_SMT_BACKEND (default OFF).
set(SOLVER_SOURCES
    smt/smt_printer.cpp
    vc/sort_mapper.cpp
    impl/solver.cpp impl/trust_to_smt.cpp impl/smt_expr_enc.cpp impl/smt_vcgen.cpp impl/smt_assembler.cpp)

trust_component(solver
    INTERFACE
    PUBLIC_DIRS impl smt vc
    PUBLIC_HEADERS smt_ast.hpp smt_printer.hpp solver.hpp trust_to_smt.hpp representation_ops.hpp
    LINK_PUBLIC diag_lib ir_lib analysis_lib types_lib ast_lib session_lib
)

include(backend_targets)

set(_solver_abs_sources "")
foreach(_s IN LISTS SOLVER_SOURCES)
    list(APPEND _solver_abs_sources "${TRUST_SRC_DIR}/solver/${_s}")
    trust_claim_sources("solver/${_s}")
endforeach()
# Условный TU: компилируется только в конфигурации WITH_SOLVER=ON (заявляется явно).
trust_claim_sources(solver/impl/solver_z3.cpp)
trust_claim_sources(backend_plugins/smt_plugin.cpp)

if(TRUST_BUILD_SMT_BACKEND)
    set(_smt_sources ${_solver_abs_sources} ${TRUST_SRC_DIR}/backend_plugins/smt_plugin.cpp)
    set(_smt_link "")
    set(_smt_defs "")
    if(WITH_SOLVER)
        list(APPEND _smt_sources ${TRUST_SRC_DIR}/solver/impl/solver_z3.cpp)
        set(_smt_link ${Z3_LIBRARIES})
        set(_smt_defs TRUST_HAS_Z3)
    endif()
    trust_add_backend_plugin(trust_backend_smt
        OUTPUT_NAME smt
        COMPONENT solver
        SOURCES ${_smt_sources}
        SYSTEM_INCLUDE ${Z3_INCLUDE_DIRS}
        LINK ${_smt_link}
        COMPILE_DEFINITIONS ${_smt_defs}
        HOST trustc
    )
else()
    # Stale plugin from a previous ON configuration: remove so runtime discovery matches this build.
    trust_disable_backend_plugin(smt)
endif()
