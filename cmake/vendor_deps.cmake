# cmake/vendor_deps.cmake
# Vendored HEAVY dependencies of the build: one libtorch tree per torch variant (for the backend
# plugins) and the std::execution reference implementation (stdexec).
#
# Scope: DOWNLOAD + EXTRACT only (into contrib/, git-ignored — NOT the build directory). This module
# carries NO selection policy: WHICH plugin serves WHICH device, its driver minimum and its runtime
# libtorch preload list come from the SINGLE-OWNER in-code table
# (include/runtime/providers/tensor_provider_variants.def, read by BOTH this module and the runtime).
# The loader (runtime) makes the choice; the build just builds.
#
# The libtorch RUNTIME search (how a loaded plugin finds libtorch) is likewise a runtime concern:
# standard paths + TRUST_TENSOR_PATH / `--trust:tensor-path=` (see the loader).

include_guard(GLOBAL)

set(TRUST_VENDOR_DIR "${CMAKE_SOURCE_DIR}/contrib" CACHE PATH
    "Vendored heavy dependencies (libtorch-<variant>/, stdexec/). git-ignored; NOT the build dir.")

# Pinned versions — kept SEPARATE from the URL paths (URLs below reference them).
set(TRUST_TORCH_VERSION "2.15.0")
set(TRUST_STDEXEC_VERSION "v0.11.0")

# -- Which torch variants the build produces --
# The PROVIDER set and its runtime facts live in include/runtime/providers/tensor_provider_variants.def
# (read by BOTH the runtime and this module). Build-only coordinates (archive directory, link
# libraries) belong to the build, not to the provider list, and are declared here keyed by the
# SAME suffix; a configure-time check keeps the two sets in sync. CPU is always present.
set(_trust_variant_def "${CMAKE_SOURCE_DIR}/include/runtime/providers/tensor_provider_variants.def")
if(NOT EXISTS "${_trust_variant_def}")
    message(FATAL_ERROR "tensor provider variant table not found: ${_trust_variant_def}")
endif()
file(STRINGS "${_trust_variant_def}" _trust_variant_rows REGEX "^TRUST_TENSOR_VARIANT\\(")
if(NOT _trust_variant_rows)
    message(FATAL_ERROR "no TRUST_TENSOR_VARIANT rows in ${_trust_variant_def}")
endif()
# suffix -> family, parsed from the shared code table.
set(_trust_variant_family "")
foreach(_row IN LISTS _trust_variant_rows)
    string(REGEX REPLACE "^TRUST_TENSOR_VARIANT\\((.*)\\)[ \t]*$" "\\1" _row_fields "${_row}")
    string(REPLACE "," ";" _row_fields "${_row_fields}")
    list(LENGTH _row_fields _n_fields)
    if(NOT _n_fields EQUAL 3)
        message(FATAL_ERROR "bad TRUST_TENSOR_VARIANT row (${_n_fields} fields, expected 3): ${_row}")
    endif()
    list(GET _row_fields 0 _suffix)
    list(GET _row_fields 1 _family)
    string(STRIP "${_suffix}" _suffix)
    string(STRIP "${_family}" _family)
    list(APPEND _trust_variant_family "${_suffix}=${_family}")
endforeach()

# Build-only: link libraries per device family (the family comes from the shared table above).
function(_trust_torch_link_libs _family _out)
    if(_family STREQUAL "Cuda")
        set(_libs "torch,c10,torch_cpu,torch_cuda,c10_cuda")
    elseif(_family STREQUAL "Rocm")
        set(_libs "torch,c10,torch_cpu,torch_hip,c10_hip")
    else()
        set(_libs "torch,c10,torch_cpu")
    endif()
    set(${_out} "${_libs}" PARENT_SCOPE)
endfunction()

# Build-only: <suffix>|<torch_dir>. MUST cover exactly the suffixes declared in the shared table
# (checked in both directions below). The archive URL is derived from torch_dir + TRUST_TORCH_VERSION;
# the versioned archive name is the pin (no separate hash is stored in the build system).
set(TRUST_TORCH_ARCHIVES
    "cpu|cpu"
    "cu132|cu132"
    "cu134|cu134"
    "rocm100|rocm10.0"
)

# Every provider in the shared table must have build coordinates.
foreach(_pair IN LISTS _trust_variant_family)
    string(REGEX REPLACE "=.*$" "" _suffix "${_pair}")
    set(_found FALSE)
    foreach(_entry IN LISTS TRUST_TORCH_ARCHIVES)
        string(REGEX REPLACE "\\|.*$" "" _asfx "${_entry}")
        if(_asfx STREQUAL _suffix)
            set(_found TRUE)
            break()
        endif()
    endforeach()
    if(NOT _found)
        message(FATAL_ERROR "variant '${_suffix}' has no build coordinates in TRUST_TORCH_ARCHIVES")
    endif()
endforeach()

set(TRUST_TORCH_VARIANTS "")
foreach(_entry IN LISTS TRUST_TORCH_ARCHIVES)
    string(REPLACE "|" ";" _parts "${_entry}")
    list(GET _parts 0 _suffix)
    list(GET _parts 1 _torch_dir)
    # Every build entry must be a declared provider (no stray archive without a code-table row).
    set(_family "")
    foreach(_pair IN LISTS _trust_variant_family)
        if(_pair MATCHES "^${_suffix}=(.*)$")
            set(_family "${CMAKE_MATCH_1}")
        endif()
    endforeach()
    if(_family STREQUAL "")
        message(FATAL_ERROR "archive for suffix '${_suffix}' has no TRUST_TENSOR_VARIANT row in the shared table")
    endif()
    _trust_torch_link_libs("${_family}" _link_libs)
    set(_url "https://download.pytorch.org/libtorch/${_torch_dir}/libtorch-shared-with-deps-${TRUST_TORCH_VERSION}%2B${_torch_dir}.zip")
    list(APPEND TRUST_TORCH_VARIANTS "${_suffix}|${_link_libs}|${_url}")
endforeach()

# Primary libtorch tree (compiler-side consumers: torch PCH, unit tests) — the CPU variant.
set(TRUST_PRIMARY_TORCH_VARIANT "cpu")

# -- Generic fetch helper (infrastructure, never policy) --
# trust_fetch(<key> <url> <strip> <sentinel> <dest> [ARCHIVE <name>]): downloads
# (unless the archive is cached by name) and extracts the archive into <dest> at CONFIGURE TIME
# (via cmake/fetch_archive.cmake) — the extracted tree is a compile prerequisite, so it must exist
# before the build starts. Idempotent: a tree whose SENTINEL is present is left untouched.
# `strip` drops that many leading path components.
function(trust_fetch _key _url _strip _sentinel _dest)
    cmake_parse_arguments(_tf "" "ARCHIVE" "" ${ARGN})
    set(_archive_name "${_tf_ARCHIVE}")
    if(_archive_name STREQUAL "")
        get_filename_component(_archive_name "${_url}" NAME)
        string(REPLACE "%2B" "+" _archive_name "${_archive_name}")
    endif()
    message(STATUS "Vendoring ${_key} -> ${_dest}")
    execute_process(
        COMMAND ${CMAKE_COMMAND}
            "-DURL=${_url}"
            "-DARCHIVE=${TRUST_VENDOR_DIR}/${_archive_name}"
            "-DDEST=${_dest}"
            "-DSTRIP=${_strip}"
            "-DSENTINEL=${_sentinel}"
            -P "${CMAKE_CURRENT_LIST_DIR}/fetch_archive.cmake"
        RESULT_VARIABLE _tf_rc
    )
    if(NOT _tf_rc EQUAL 0)
        message(FATAL_ERROR "Vendoring ${_key} failed: ${_url} (fetch_archive.cmake rc=${_tf_rc})")
    endif()
endfunction()

foreach(_entry IN LISTS TRUST_TORCH_VARIANTS)
    string(REPLACE "|" ";" _parts "${_entry}")
    list(GET _parts 0 _suffix)
    list(GET _parts 2 _url)
    # strip the archive's top `libtorch/` dir -> tree = contrib/libtorch-<suffix>/{include,lib}
    trust_fetch("torch_${_suffix}" "${_url}" 1 "include/torch/csrc/api/include"
                "${TRUST_VENDOR_DIR}/libtorch-${_suffix}")
endforeach()

# -- stdexec (NVIDIA/stdexec, std::execution P2300 reference implementation) --
trust_fetch("stdexec"
    "https://codeload.github.com/NVIDIA/stdexec/tar.gz/refs/tags/${TRUST_STDEXEC_VERSION}"
    1 "include/stdexec" "${TRUST_VENDOR_DIR}/stdexec"
    ARCHIVE "stdexec-${TRUST_STDEXEC_VERSION}.tar.gz")
set(TRUST_STDEXEC_ROOT "${TRUST_VENDOR_DIR}/stdexec")
