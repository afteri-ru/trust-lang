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
# NOTE: the package identity and the configured build/check scripts below are ALWAYS (re)generated,
# so they never go stale when TRUST_BUILD_PACKAGE is OFF after a version/ABI bump (a stale check
# script would pin an outdated plugin SONAME). Only the artifact TARGETS are gated (bottom of file).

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

# -- Debian package identity -- (Debian/LLVM convention: the package name carries the release SERIES,
# so several series are co-installable; the version lives in the `Version:` field.)
set(TRUST_PKG_NAME "trust-lang-${TRUST_VERSION_MAJOR}")
# The playground service is a separate package: installing the toolchain must not install/enable a
# network daemon. It ships trust-playground (the executor mode is the default) and depends on the
# toolchain package for trust-lsp and the runtime libraries.
set(TRUST_PKG_PLAYGROUND_NAME "trust-playground-${TRUST_VERSION_MAJOR}")
# update-alternatives priority for the unversioned entry points (/usr/bin/trustc): a later series wins.
math(EXPR TRUST_PKG_ALT_PRIORITY "${TRUST_VERSION_MAJOR} + 1")

# Deb architecture names differ from our normalized arch tag.
if(TRUST_PKG_ARCH STREQUAL "x86_64")
    set(TRUST_DEB_ARCH "amd64")
elseif(TRUST_PKG_ARCH STREQUAL "aarch64")
    set(TRUST_DEB_ARCH "arm64")
else()
    set(TRUST_DEB_ARCH "${TRUST_PKG_ARCH}")
endif()

# -- Distribution artifact naming (SINGLE OWNER: this file) --
# Each artifact FORMAT follows its own ecosystem convention; every name is derived here:
#   .deb    (Debian Policy, clang/LLVM scheme — the package name carries the release SERIES):
#             <package>_<version>_<arch>.deb
#             package = trust-lang-<major> | trust-playground-<major>,
#             version = TRUST_DEB_VERSION (release: X.Y.Z; dev: X.Y.Z~<YYYYMMDD>.<hash>, sorts below release),
#             arch    = TRUST_DEB_ARCH (amd64 | arm64 | ...) — same identity as the .deb control fields;
#   .tar.gz (binary distribution, Go/Prometheus/LLVM scheme):
#             <name>-<version>-<os>-<arch>.tar.gz
#             version = TRUST_VERSION (release: clean X.Y.Z; dev: X.Y.Z-<git_hash>), os/arch = TRUST_PKG_OS/ARCH;
#   .vsix   (VS Code extension, vsce scheme; the extension is portable JS — no platform suffix):
#             <name>-<version>.vsix — version = TRUST_VERSION (semver, equal to the embedded extension version).
# Consumers take the configured stems/paths from here; no .cmake.in re-derives the formula.
function(trust_deb_stem _out _package)
    set(${_out} "${_package}_${TRUST_DEB_VERSION}_${TRUST_DEB_ARCH}" PARENT_SCOPE)
endfunction()

# Distribution artifacts (tarball, .deb, .vsix) live in a dedicated _build/dist directory.
set(TRUST_PKG_DIST_DIR "${CMAKE_BINARY_DIR}/dist")
file(MAKE_DIRECTORY "${TRUST_PKG_DIST_DIR}")
trust_deb_stem(TRUST_PKG_DEB_STEM "${TRUST_PKG_NAME}")
trust_deb_stem(TRUST_PKG_PLAYGROUND_DEB_STEM "${TRUST_PKG_PLAYGROUND_NAME}")
set(TRUST_PKG_DEB "${TRUST_PKG_DIST_DIR}/${TRUST_PKG_DEB_STEM}.deb")
set(TRUST_PKG_PLAYGROUND_DEB "${TRUST_PKG_DIST_DIR}/${TRUST_PKG_PLAYGROUND_DEB_STEM}.deb")
set(TRUST_PKG_STEM "trust-lang-${TRUST_VERSION}-${TRUST_PKG_OS}-${TRUST_PKG_ARCH}")
set(TRUST_PKG_ARCHIVE "${TRUST_PKG_DIST_DIR}/${TRUST_PKG_STEM}.tar.gz")
set(TRUST_PKG_STAGING "${CMAKE_BINARY_DIR}/package/${TRUST_PKG_STEM}")
set(TRUST_VSIX_STEM "trust-lang-${TRUST_VERSION}")

message(STATUS "Package stem:  ${TRUST_PKG_STEM}")
message(STATUS "Package arch:  ${TRUST_PKG_ARCHIVE}")

# Both distribution artifacts depend on the same produced binaries; keep the list in one place.
set(TRUST_DIST_DEPENDS trustc trust-lsp trust-playground trust-import trust_runtime trust_runtime_static)

# -- Distribution layout (single owner: cmake/dist_layout.cmake) --
# Configured here (always, like the build/check scripts below) so the layout never goes stale.
configure_file(
    ${CMAKE_CURRENT_SOURCE_DIR}/cmake/dist_layout.cmake.in
    ${CMAKE_BINARY_DIR}/cmake/dist_layout.cmake
    @ONLY
)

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
if(TRUST_BUILD_PACKAGE)
    trust_artifact_target(package ALL
        COMMENT "Building distribution archive ${TRUST_PKG_ARCHIVE}"
        COMMAND ${CMAKE_COMMAND} -P ${CMAKE_BINARY_DIR}/cmake/make_package.cmake
        DEPENDS ${TRUST_DIST_DEPENDS}
    )
endif()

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

set(TRUST_PKG_MAINTAINER "Trust Language Developers")
set(TRUST_PKG_HOMEPAGE "https://github.com/afteri-ru/trust-lang")

configure_file(
    ${CMAKE_CURRENT_SOURCE_DIR}/cmake/make_deb.cmake.in
    ${CMAKE_BINARY_DIR}/cmake/make_deb.cmake
    @ONLY
)
configure_file(
    ${CMAKE_CURRENT_SOURCE_DIR}/cmake/make_deb_playground.cmake.in
    ${CMAKE_BINARY_DIR}/cmake/make_deb_playground.cmake
    @ONLY
)
configure_file(
    ${CMAKE_CURRENT_SOURCE_DIR}/cmake/check_deb.cmake.in
    ${CMAKE_BINARY_DIR}/cmake/check_deb.cmake
    @ONLY
)
configure_file(
    ${CMAKE_CURRENT_SOURCE_DIR}/cmake/check_playground_service.cmake.in
    ${CMAKE_BINARY_DIR}/cmake/check_playground_service.cmake
    @ONLY
)

if(TRUST_BUILD_PACKAGE)
    if(DPKG_DEB_EXECUTABLE)
        # `ALL` only when dpkg tooling is present; otherwise a normal build must not
        # depend on Debian-only tools. Clean-tree pre-check — в общем helper.
        trust_artifact_target(deb ALL
            COMMENT "Building Debian packages (${TRUST_PKG_NAME}, ${TRUST_PKG_PLAYGROUND_NAME})"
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
endif()

# -- `dist`: build ALL distribution artifacts in one call --
# The archive and the .deb are the distribution outputs when packaging is enabled; the VSIX is added
# when its target exists (TRUST_BUILD_VSIX). All land in <build>/dist.
if(TRUST_BUILD_PACKAGE)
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
endif()
