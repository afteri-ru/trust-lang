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
        trust_llvm
)

# LLVM/Clang implementation behind libtrust-llvm.so: claimed explicitly (built outside the
# manifest target, like runtime/tensor.cpp). Plain-API bridge keeps it free of project deps.
trust_claim_sources(
    llvmgen/impl/mangle_service.cpp
    llvmgen/impl/llvm_bridge.cpp
    llvmgen/impl/object_emit.cpp
)
add_library(trust_llvm SHARED
    ${TRUST_SRC_DIR}/llvmgen/impl/mangle_service.cpp
    ${TRUST_SRC_DIR}/llvmgen/impl/llvm_bridge.cpp
    ${TRUST_SRC_DIR}/llvmgen/impl/object_emit.cpp
)
target_include_directories(trust_llvm PRIVATE ${PROJECT_INCLUDE_DIR})
target_include_directories(trust_llvm SYSTEM PRIVATE ${LLVM_INCLUDE_DIRS})
target_link_libraries(trust_llvm PRIVATE LLVM clang-cpp)
set_target_properties(trust_llvm PROPERTIES OUTPUT_NAME trust-llvm)
