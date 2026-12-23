# cmake/generate_files.cmake

configure_file(
    ${CMAKE_CURRENT_SOURCE_DIR}/include/trust/version.h.in.cmake
    ${CMAKE_BINARY_DIR}/include/trust/version.h
    @ONLY
)

# Generate makefile_build.hpp with the Makefile template embedded as a C++ string
configure_file(
    ${CMAKE_CURRENT_SOURCE_DIR}/include/toolchain/build/makefile_build.hpp.in
    ${CMAKE_BINARY_DIR}/gen/toolchain/makefile_build.hpp
    @ONLY
)
add_custom_target(generate_makefile_header
    DEPENDS "${CMAKE_BINARY_DIR}/gen/toolchain/makefile_build.hpp"
)

# Компилятор C++ по умолчанию — нейтральный сгенерированный заголовок пакета `trust`
# (не принадлежит `toolchain`: значение нужно CLI/драйверу, а `pipeline` не должен зависеть
# от `toolchain` — [toolchain.outside-pipeline]/[component.acyclic-graph]).
configure_file(
    ${CMAKE_CURRENT_SOURCE_DIR}/include/trust/default_compiler.h.in.cmake
    ${CMAKE_BINARY_DIR}/include/trust/default_compiler.h
    @ONLY
)

# ccache по умолчанию для generated-сборки (путь детектит cmake/ccache.cmake;
# сюда он приходит через dependencies → trust_ccache_setup, PARENT_SCOPE).
configure_file(
    ${CMAKE_CURRENT_SOURCE_DIR}/include/trust/default_ccache.h.in.cmake
    ${CMAKE_BINARY_DIR}/include/trust/default_ccache.h
    @ONLY
)

# LLVM runtime archive (C++ ABI shim linked into programs produced by the LLVM backend).
set(TRUST_LLVM_RUNTIME_ARCHIVE_PATH "${CMAKE_BINARY_DIR}/libtrust_llvm_rt.a")
configure_file(
    ${CMAKE_CURRENT_SOURCE_DIR}/include/trust/llvm_runtime.h.in.cmake
    ${CMAKE_BINARY_DIR}/include/trust/llvm_runtime.h
    @ONLY
)

configure_file(
    ${CMAKE_CURRENT_SOURCE_DIR}/test/lit/lit.cfg.py.in
    ${CMAKE_BINARY_DIR}/test/lit/lit.cfg.py
    @ONLY
)
add_custom_target(generate_lit_cfg_py
    DEPENDS "${CMAKE_BINARY_DIR}/test/lit/lit.cfg.py"
)