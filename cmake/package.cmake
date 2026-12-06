# cmake/package.cmake
# Distribution archive target.
#
# Produces a self-contained tarball for installation/distribution with an
# identifier that embeds the build attributes: effective version (release -> clean,
# without git hash), target OS and architecture, build date. The git hash stays
# available inside the archive manifest. The archive name and the file list are platform
# derived (CMAKE_SYSTEM_NAME / CMAKE_SYSTEM_PROCESSOR), so the same logic works
# for a native Linux build, a WSL2 build and, later, a native Windows build.

# trust_artifact_target(<name> [ALL] COMMENT <text> COMMAND <cmd...> DEPENDS <target...>)
# ЕДИНСТВЕННАЯ регистрация артефакта дистрибутива (архив, .deb, .vsix): clean-tree pre-check
# (артефакт встраивает VERSION/TRUST_VERSION и должен соответствовать закоммиченному
# состоянию, см. cmake/require_clean_tree.cmake) + скрипт сборки артефакта.
function(trust_artifact_target _name)
    cmake_parse_arguments(A "ALL" "COMMENT" "COMMAND;DEPENDS" ${ARGN})
    if(NOT A_COMMAND)
        message(FATAL_ERROR "trust_artifact_target(${_name}): COMMAND is required")
    endif()
    set(_all "")
    if(A_ALL)
        set(_all "ALL")
    endif()
    add_custom_target(${_name} ${_all}
        COMMAND ${CMAKE_COMMAND} -P ${CMAKE_BINARY_DIR}/cmake/require_clean_tree.cmake
        COMMAND ${A_COMMAND}
        DEPENDS ${A_DEPENDS}
        COMMENT "${A_COMMENT}"
    )
endfunction()

# Gated by the top-level option TRUST_BUILD_PACKAGE (default ON for release builds,
# OFF for dev): the `package`/`deb` targets (and the configured build/check scripts)
# exist only when the option is ON. Without it the distribution archive and the Debian
# package are neither built nor tested. Normally the archive + .deb are produced ONLY in
# release builds (CMAKE_BUILD_TYPE=Release); the option can be forced ON on a dev build to
# run/verify the package tests.
if(TRUST_BUILD_PACKAGE)

# -- Target OS tag (lowercase, short) --
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set(TRUST_PKG_OS "linux")
elseif(CMAKE_SYSTEM_NAME STREQUAL "Windows")
    set(TRUST_PKG_OS "windows")
elseif(CMAKE_SYSTEM_NAME STREQUAL "Darwin")
    set(TRUST_PKG_OS "darwin")
else()
    string(TOLOWER "${CMAKE_SYSTEM_NAME}" TRUST_PKG_OS)
endif()

# -- Architecture tag (normalized) --
set(_pkg_arch "${CMAKE_SYSTEM_PROCESSOR}")
if(_pkg_arch MATCHES "x86_64|AMD64|amd64|x64")
    set(TRUST_PKG_ARCH "x86_64")
elseif(_pkg_arch MATCHES "aarch64|arm64|ARM64")
    set(TRUST_PKG_ARCH "aarch64")
else()
    string(TOLOWER "${_pkg_arch}" TRUST_PKG_ARCH)
endif()

# -- Archive identity --
# Name uses the EFFECTIVE version (TRUST_VERSION): on a release build that is the clean
# short version (no git hash), which is exactly the release artifact naming we want.
# The git hash remains traceable via the manifest inside the archive (VersionFull/GitHash).
set(TRUST_PKG_STEM "trust-lang-${TRUST_VERSION}-${TRUST_PKG_OS}-${TRUST_PKG_ARCH}")
# Distribution artifacts (tarball + .vsix) live in a dedicated _build/dist directory.
set(TRUST_PKG_DIST_DIR "${CMAKE_BINARY_DIR}/dist")
file(MAKE_DIRECTORY "${TRUST_PKG_DIST_DIR}")
set(TRUST_PKG_ARCHIVE "${TRUST_PKG_DIST_DIR}/${TRUST_PKG_STEM}.tar.gz")
set(TRUST_PKG_STAGING "${CMAKE_BINARY_DIR}/package/${TRUST_PKG_STEM}")

message(STATUS "Package stem:  ${TRUST_PKG_STEM}")
message(STATUS "Package arch:  ${TRUST_PKG_ARCHIVE}")

# Both distribution artifacts depend on the same produced binaries; keep the list in one place.
set(TRUST_DIST_DEPENDS trustc trust-lsp trust-playground trust_runtime trust_runtime_static)

# Every declared tensor backend variant ships a plugin in the distribution; the packaging tests pin
# this exact set (single owner of the variant list: cmake/vendor_deps.cmake, from the .def table).
set(TRUST_PKG_EXPECTED_PLUGINS "")
foreach(_variant_entry IN LISTS TRUST_TORCH_VARIANTS)
    string(REPLACE "|" ";" _variant_parts "${_variant_entry}")
    list(GET _variant_parts 0 _variant_suffix)
    list(APPEND TRUST_PKG_EXPECTED_PLUGINS "libtrust_tensor_torch_${_variant_suffix}.so.${TRUST_TENSOR_BACKEND_ABI_MAJOR}")
endforeach()

# -- Build-time script (configured once, run via cmake -P at build time) --
configure_file(
    ${CMAKE_CURRENT_SOURCE_DIR}/cmake/make_package.cmake.in
    ${CMAKE_BINARY_DIR}/cmake/make_package.cmake
    @ONLY
)

# -- Package target --
# `ALL`: архив собирается как часть обычной сборки (`cmake --build _build`),
# независимо от шагов выполнения тестов (test-бинарники и ctest не требуются).
# Явный запуск по-прежнему возможен: `cmake --build _build --target package`.
# Регистрация — через общий helper (clean-tree pre-check + скрипт сборки).
trust_artifact_target(package ALL
    COMMENT "Building distribution archive ${TRUST_PKG_ARCHIVE}"
    COMMAND ${CMAKE_COMMAND} -P ${CMAKE_BINARY_DIR}/cmake/make_package.cmake
    DEPENDS ${TRUST_DIST_DEPENDS}
)

# -- Test script (configured here; the add_test registration lives in the root
# CMakeLists.txt after enable_testing(), because add_test requires it) --
configure_file(
    ${CMAKE_CURRENT_SOURCE_DIR}/cmake/check_package.cmake.in
    ${CMAKE_BINARY_DIR}/cmake/check_package.cmake
    @ONLY
)

# -- Debian package (.deb) for automatic installation (apt/dpkg) --
# Only enabled when the dpkg tooling is available (Linux/Ubuntu/Debian hosts).
find_program(DPKG_DEB_EXECUTABLE NAMES dpkg-deb)
find_program(DPKG_SHLIBDEPS_EXECUTABLE NAMES dpkg-shlibdeps)

# Deb architecture names differ from our normalized arch tag.
if(TRUST_PKG_ARCH STREQUAL "x86_64")
    set(TRUST_DEB_ARCH "amd64")
elseif(TRUST_PKG_ARCH STREQUAL "aarch64")
    set(TRUST_DEB_ARCH "arm64")
else()
    set(TRUST_DEB_ARCH "${TRUST_PKG_ARCH}")
endif()
set(TRUST_PKG_MAINTAINER "Trust Language Developers")
set(TRUST_PKG_HOMEPAGE "https://github.com/afteri-ru/trust-lang")

configure_file(
    ${CMAKE_CURRENT_SOURCE_DIR}/cmake/make_deb.cmake.in
    ${CMAKE_BINARY_DIR}/cmake/make_deb.cmake
    @ONLY
)
configure_file(
    ${CMAKE_CURRENT_SOURCE_DIR}/cmake/check_deb.cmake.in
    ${CMAKE_BINARY_DIR}/cmake/check_deb.cmake
    @ONLY
)

if(DPKG_DEB_EXECUTABLE)
    # `ALL` only when dpkg tooling is present; otherwise a normal build must not
    # depend on Debian-only tools. Clean-tree pre-check — в общем helper.
    trust_artifact_target(deb ALL
        COMMENT "Building Debian package (trust-lang_${TRUST_DEB_VERSION}_${TRUST_DEB_ARCH}.deb)"
        COMMAND ${CMAKE_COMMAND} -P ${CMAKE_BINARY_DIR}/cmake/make_deb.cmake
        DEPENDS ${TRUST_DIST_DEPENDS}
    )
    message(STATUS "Deb package enabled (dpkg-deb: ${DPKG_DEB_EXECUTABLE})")
else()
    add_custom_target(deb
        COMMAND ${CMAKE_COMMAND} -E echo "dpkg-deb not found; .deb package target disabled"
    )
    message(STATUS "dpkg-deb not found; .deb package target disabled")
endif() # DPKG_DEB_EXECUTABLE

# -- `dist`: build ALL distribution artifacts in one call --
# The archive and the .deb are the distribution outputs when packaging is enabled; the VSIX is added
# when its target exists (TRUST_BUILD_VSIX). All land in <build>/dist.
add_custom_target(dist
    COMMENT "Build all distribution artifacts (archive + deb [+ vsix]) into <build>/dist"
)
add_dependencies(dist package)
if(TARGET deb)
    add_dependencies(dist deb)
endif()
if(TARGET vsix-trust-lang)
    add_dependencies(dist vsix-trust-lang)
endif()

endif() # TRUST_BUILD_PACKAGE
