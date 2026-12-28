# include/trust_import/CMakeLists.txt
# trust-import: C++ header -> TrustLang interface module generator.
# Component library `trust_import_lib` + executable `trust-import` (shipped in distribution).
# Enabled by TRUST_BUILD_IMPORT_TOOL (Clang static libraries are required only when ON).

if(TRUST_BUILD_IMPORT_TOOL)
    if(DEFINED CLANG_VERSION)
        set(_trust_import_clang_version "${CLANG_VERSION}")
    else()
        set(_trust_import_clang_version "24")
    endif()
    find_program(TRUST_IMPORT_LLVM_CONFIG
        NAMES llvm-config-${_trust_import_clang_version} llvm-config
        HINTS "/usr/lib/llvm-${_trust_import_clang_version}/bin"
        REQUIRED)
    execute_process(COMMAND ${TRUST_IMPORT_LLVM_CONFIG} --includedir
        OUTPUT_VARIABLE _trust_import_llvm_include_dir
        OUTPUT_STRIP_TRAILING_WHITESPACE
        COMMAND_ERROR_IS_FATAL ANY)
    execute_process(COMMAND ${TRUST_IMPORT_LLVM_CONFIG} --libdir
        OUTPUT_VARIABLE _trust_import_llvm_library_dir
        OUTPUT_STRIP_TRAILING_WHITESPACE
        COMMAND_ERROR_IS_FATAL ANY)
    execute_process(COMMAND ${TRUST_IMPORT_LLVM_CONFIG} --link-static --libs
        OUTPUT_VARIABLE _trust_import_llvm_static_libs
        OUTPUT_STRIP_TRAILING_WHITESPACE
        COMMAND_ERROR_IS_FATAL ANY)
    execute_process(COMMAND ${TRUST_IMPORT_LLVM_CONFIG} --link-static --system-libs
        OUTPUT_VARIABLE _trust_import_llvm_system_libs
        OUTPUT_STRIP_TRAILING_WHITESPACE
        COMMAND_ERROR_IS_FATAL ANY)
    separate_arguments(_trust_import_llvm_static_libs_list UNIX_COMMAND "${_trust_import_llvm_static_libs}")
    separate_arguments(_trust_import_llvm_system_libs_list UNIX_COMMAND "${_trust_import_llvm_system_libs}")
    file(GLOB _trust_import_clang_static_libs "${_trust_import_llvm_library_dir}/libclang*.a")
    if(NOT _trust_import_clang_static_libs)
        message(FATAL_ERROR "static clang libraries not found in ${_trust_import_llvm_library_dir} (libclang*.a); "
                            "install libclang-${_trust_import_clang_version}-dev")
    endif()
    set(_trust_import_clang_resource_dir "${_trust_import_llvm_library_dir}/clang/${_trust_import_clang_version}")
    if(NOT IS_DIRECTORY "${_trust_import_clang_resource_dir}")
        file(GLOB _trust_import_resource_dirs LIST_DIRECTORIES true "${_trust_import_llvm_library_dir}/clang/*")
        list(SORT _trust_import_resource_dirs)
        list(REVERSE _trust_import_resource_dirs)
        list(LENGTH _trust_import_resource_dirs _trust_import_resource_count)
        if(_trust_import_resource_count GREATER 0)
            list(GET _trust_import_resource_dirs 0 _trust_import_clang_resource_dir)
        endif()
    endif()

    trust_component(trust_import
        PUBLIC_HEADERS
            attributes.hpp emit.hpp extract.hpp merge.hpp model.hpp naming.hpp standards.hpp types.hpp
        INTERNAL_DIRS core app
        SOURCES
            core/standards.cpp
            core/attributes.cpp
            core/naming.cpp
            core/types.cpp
            core/extract.cpp
            core/merge.cpp
            core/emit.cpp
        LINK_PRIVATE attrs_lib types_lib
        SYSTEM_INCLUDE_PRIVATE "${_trust_import_llvm_include_dir}"
        COMPILE_OPTIONS -Wall -Wextra -Wpedantic -Werror -Wold-style-cast -Wreorder -Wnon-virtual-dtor -Woverloaded-virtual
)

    target_compile_definitions(trust_import_lib PRIVATE
        TRUST_IMPORT_CLANG_RESOURCE_DIR="${_trust_import_clang_resource_dir}"
    )
    target_link_directories(trust_import_lib PUBLIC "${_trust_import_llvm_library_dir}")
    target_link_libraries(trust_import_lib PUBLIC
        -Wl,--start-group ${_trust_import_clang_static_libs} -Wl,--end-group
        ${_trust_import_llvm_static_libs_list}
        ${_trust_import_llvm_system_libs_list}
    )

    trust_claim_sources(trust_import/app/main.cpp)
    add_executable(trust-import ${TRUST_SRC_DIR}/trust_import/app/main.cpp)
    target_include_directories(trust-import PRIVATE "${PROJECT_INCLUDE_DIR}")
    target_include_directories(trust-import SYSTEM PRIVATE "${_trust_import_llvm_include_dir}")
    target_link_libraries(trust-import PRIVATE trust_import_lib)
    target_compile_options(trust-import PRIVATE
        -Wall -Wextra -Wpedantic -Werror -Wold-style-cast -Wreorder -Wnon-virtual-dtor -Woverloaded-virtual
    )
    target_compile_definitions(trust-import PRIVATE
        TRUST_IMPORT_LLVM_LIBRARY_DIR="${_trust_import_llvm_library_dir}"
        TRUST_IMPORT_CLANG_RESOURCE_DIR="${_trust_import_clang_resource_dir}"
    )
else()
    # TRUST_BUILD_IMPORT_TOOL=OFF: манифест не объявляется, но TU компонента существуют в дереве.
    # Заявляем их явно (как условные TU trust-dap / solver_z3): иначе trust_component_verify_sources
    # считает их сиротами и configure падает в dev-сборке (дефолт опции OFF).
    trust_claim_sources(
        trust_import/app/main.cpp
        trust_import/core/attributes.cpp
        trust_import/core/emit.cpp
        trust_import/core/extract.cpp
        trust_import/core/merge.cpp
        trust_import/core/naming.cpp
        trust_import/core/standards.cpp
        trust_import/core/types.cpp
    )
endif()
