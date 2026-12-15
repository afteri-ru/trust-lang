# cmake/runtime_targets.cmake
# Сборочные цели runtime-библиотеки `trust-runtime` и always-built плагина `tensor` (libtrust_tensor.so).
# Манифест компонента `include/runtime` остаётся декларативным (trust_component + claim sources).

# -- Library: trust-runtime (shared trust-runtime.so + static trust-runtime.a) --
# One runtime implementation built in two flavours: the dynamic library and the static library.
# The shared one is produced as trust-runtime.so, the static one as trust-runtime.a (both under the
# same OUTPUT_NAME 'trust-runtime', PREFIX ""). Public runtime headers (e.g. trust/assert.hpp)
# are NOT embedded into the libraries: they are delivered by the standard library package
# (share/trust/stdlib.trust, include/trust/). Generated programs link against the static library
# by default (the executable carries the runtime code and needs no trust-runtime.so at run time).
function(trust_add_runtime_flavour _variant)
    set(_srcs
        ${TRUST_SRC_DIR}/utils/io/io.cpp
        ${TRUST_SRC_DIR}/utils/proc/backtrace.cpp
        ${TRUST_SRC_DIR}/runtime/thread_pool_engine.cpp
    )
    if(_variant STREQUAL "SHARED")
        set(_target trust_runtime)
        set(_outdir_prop LIBRARY_OUTPUT_DIRECTORY)
    else()
        set(_target trust_runtime_static)
        set(_outdir_prop ARCHIVE_OUTPUT_DIRECTORY)
    endif()
    add_library(${_target} ${_variant} ${_srcs})
    # Заголовки встроенных типов публикуются как "trust/<h>.hpp" (include/runtime/trust/...):
    # include/runtime нужен ТОЛЬКО для компиляции самой runtime-библиотеки (реализация по
    # умолчанию). В общие include-пути компилятора он не входит: переопределяемые заголовки
    # не должны быть доступны компилятору как обычные файлы.
    target_include_directories(${_target} PRIVATE ${PROJECT_INCLUDE_DIR} ${PROJECT_INCLUDE_DIR}/runtime)
    # The coroutine executor (trust::ThreadPool) is implemented on std::execution (stdexec); the
    # engine TU lives in the runtime library so generated programs never compile stdexec headers.
    target_link_libraries(${_target} PUBLIC gmp_interface)
    target_link_libraries(${_target} PRIVATE trust_stdexec Threads::Threads)
    set_target_properties(${_target} PROPERTIES
        OUTPUT_NAME "trust-runtime"
        PREFIX ""
        ${_outdir_prop} ${CMAKE_BINARY_DIR}
    )
    # Shared convention (unified numbering, SAME as the tensor loader): the real file carries the full
    # toolchain version, the SONAME and the link name carry the release series (major). The static
    # archive has no versioning.
    if(_variant STREQUAL "SHARED")
        set_target_properties(${_target} PROPERTIES
            VERSION "${TRUST_VERSION_SHORT}"
            SOVERSION "${TRUST_VERSION_MAJOR}"
        )
    endif()
    # The trust CLI needs the built .so/.a at link time, so building
    # `trustc` must also build this flavour.
    add_dependencies(trustc ${_target})
endfunction()

trust_add_runtime_flavour(SHARED)
trust_add_runtime_flavour(STATIC)

# -- Library: tensor runtime (front loader; NO torch) --
# Implements the public front C ABI (stdlib/core/tensor_runtime.hpp) by forwarding to a
# swappable backend plugin loaded with dlopen/dlsym. Torch lives ONLY in the plugins; the loader
# stays torch-agnostic. Shipped as libtrust_tensor.so.<major> (SONAME carries the release series).
add_library(tensor SHARED
    ${TRUST_SRC_DIR}/runtime/tensor.cpp
)
target_include_directories(tensor PRIVATE
    ${PROJECT_INCLUDE_DIR}
    ${CMAKE_BINARY_DIR}/include
)
target_link_libraries(tensor PRIVATE ${CMAKE_DL_LIBS})
set_target_properties(tensor PROPERTIES
    OUTPUT_NAME "trust_tensor"
    VERSION "${TRUST_VERSION_SHORT}"
    SOVERSION "${TRUST_VERSION_MAJOR}"
    BUILD_RPATH_USE_ORIGIN ON
    INSTALL_RPATH "$ORIGIN"
)
add_dependencies(trustc tensor)

# -- Tensor provider plugins (one .so per declared torch variant) --
# The variant set (suffix + link libraries + source URL) is owned by cmake/vendor_deps.cmake. This
# module only BUILDS one plugin per variant and links its own libtorch tree (already fetched at
# CONFIGURE time). It carries NO selection logic: the plugin's runtime facts
# (vendor/family/driver_min/runtime libtorch preload list) come from the SINGLE-OWNER in-code table
# (tensor_provider_variants.def) via `describe_provider` — the table is the single source of truth.
function(trust_add_tensor_provider _suffix _link_libs)
    set(_torch_root "${TRUST_VENDOR_DIR}/libtorch-${_suffix}")
    set(_target tensor_torch_${_suffix})
    add_library(${_target} SHARED ${TRUST_SRC_DIR}/runtime/providers/torch.cpp)
    target_include_directories(${_target} PRIVATE
        ${PROJECT_INCLUDE_DIR}
        ${CMAKE_BINARY_DIR}/include
    )
    target_include_directories(${_target} SYSTEM PRIVATE
        ${_torch_root}/include
        ${_torch_root}/include/torch/csrc/api/include
    )
    target_link_directories(${_target} PRIVATE ${_torch_root}/lib)
    target_link_libraries(${_target} PRIVATE ${_link_libs})
    # Relocatable RPATH: the BUILD tree gets a $ORIGIN-relative path to the fetched tree (no absolute
    # path is embedded); the INSTALLED plugin uses "$ORIGIN" only — a dev path is never written into
    # a release artifact. At run time libtorch is resolved by the loader policy (standard paths +
    # TRUST_TENSOR_PATH / --trust:tensor-path=).
    file(RELATIVE_PATH _torch_rel "${CMAKE_BINARY_DIR}" "${_torch_root}/lib")
    # Clang/LLVM convention: the real artifact carries the ABI major
    # (libtrust-tensor-torch-<v>-<abi>.so); the versionless name (libtrust-tensor-torch-<v>.so) is a
    # symlink created next to it.
    set_target_properties(${_target} PROPERTIES
        OUTPUT_NAME "trust-tensor-torch-${_suffix}-${TRUST_VERSION_MAJOR}"
        SKIP_BUILD_RPATH TRUE
        INSTALL_RPATH "$ORIGIN"
    )
    add_custom_command(TARGET ${_target} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E rm -f "${CMAKE_BINARY_DIR}/libtrust-tensor-torch-${_suffix}.so"
        COMMAND ${CMAKE_COMMAND} -E create_symlink
                "libtrust-tensor-torch-${_suffix}-${TRUST_VERSION_MAJOR}.so"
                "${CMAKE_BINARY_DIR}/libtrust-tensor-torch-${_suffix}.so"
        COMMENT "Creating versionless tensor provider symlink libtrust-tensor-torch-${_suffix}.so"
    )
    target_link_options(${_target} PRIVATE "-Wl,-rpath,\$ORIGIN/${_torch_rel}")
    add_dependencies(trustc ${_target})
endfunction()

foreach(_entry IN LISTS TRUST_TORCH_VARIANTS)
    string(REPLACE "|" ";" _parts "${_entry}")
    list(GET _parts 0 _suffix)
    list(GET _parts 1 _link_libs_inline)
    string(REPLACE "," ";" _link_libs "${_link_libs_inline}")
    trust_add_tensor_provider("${_suffix}" "${_link_libs}")
endforeach()
