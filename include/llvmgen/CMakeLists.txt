# include/llvmgen/CMakeLists.txt
# Native LLVM backend component:
#   * `llvmgen_lib` (static, default target) — HIR lowering + diagnostics, linked into trustc;
#   * `trust_llvm` (SHARED, libtrust-llvm.so) — LLVM/Clang implementation (IR bridge, object
#     emission, Clang mangling); links ONLY LLVM/Clang (no project static libs -> no duplicated
#     diagnostics/AST state and no global PIC requirement).
# The pipeline stage `Llvm` lives in `pipeline/backend/backend_llvm.cpp` (same split as C++/transpiler).

trust_component(llvmgen
    KIND library
    PUBLIC_HEADERS llvmgen.hpp diag.hpp
    INTERNAL_DIRS impl
    SOURCES impl/codegen.cpp
    LINK_PUBLIC ir_lib diag_lib
    LINK_PRIVATE
        session_lib attrs_lib ast_lib target_lib types_lib
)

# LLVM/Clang implementation behind libtrust-llvm.so: claimed explicitly and built only with the
# backend. The lowering TU (codegen.cpp) is a manifest source that compiles to an EMPTY TU when the
# backend is off (TRUST_HAS_LLVM_BACKEND undefined) - no LLVM/Clang and no lowering is compiled.
trust_claim_sources(
    llvmgen/impl/mangle_service.cpp
    llvmgen/impl/llvm_bridge.cpp
    llvmgen/impl/object_emit.cpp
)

if(TRUST_BUILD_LLVM_BACKEND)
# The HIR lowering needs the LLVM/Clang facade: link it and enable the lowering body in codegen.cpp.
target_link_libraries(llvmgen_lib PRIVATE trust_llvm)
target_compile_definitions(llvmgen_lib PRIVATE TRUST_HAS_LLVM_BACKEND=1)
add_library(trust_llvm SHARED
    ${TRUST_SRC_DIR}/llvmgen/impl/mangle_service.cpp
    ${TRUST_SRC_DIR}/llvmgen/impl/llvm_bridge.cpp
    ${TRUST_SRC_DIR}/llvmgen/impl/object_emit.cpp
)
target_include_directories(trust_llvm PRIVATE ${PROJECT_INCLUDE_DIR})
target_include_directories(trust_llvm SYSTEM PRIVATE ${LLVM_INCLUDE_DIRS})
target_link_libraries(trust_llvm PRIVATE LLVM clang-cpp)
set_target_properties(trust_llvm PROPERTIES OUTPUT_NAME trust-llvm)
endif()
