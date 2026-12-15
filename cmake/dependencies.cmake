# cmake/dependencies.cmake
# Find required tools, libraries and create utility targets

# -- Required tools --
find_package(GTest REQUIRED)
find_program(FLEX_EXECUTABLE flex REQUIRED)
find_program(BISON_EXECUTABLE NAMES bison REQUIRED)
# `lit` в дистрибутивах LLVM ставится как `lit-<version>` или как `lit` в каталоге LLVM
# (`<prefix>/lib/llvm-<version>/bin`); берём любой из них, ищем и рядом с LLVM версии сборки,
# безымянный `lit` есть не всегда.
find_program(LIT_EXECUTABLE NAMES lit lit-${CLANG_VERSION} REQUIRED
    HINTS "/usr/lib/llvm-${CLANG_VERSION}/bin" "/usr/local/lib/llvm-${CLANG_VERSION}/bin")

# -- Required libraries --
find_package(PkgConfig REQUIRED)
pkg_check_modules(ZSTD REQUIRED IMPORTED_TARGET libzstd)
pkg_check_modules(GMP REQUIRED gmp)

find_package(nlohmann_json REQUIRED)
# std::thread / pthread for the runtime executor engine (trust::ThreadPool on std::execution).
find_package(Threads REQUIRED)

# -- toml++ (TOML-парсер/сериализатор для метаинформации пакетов) --
find_package(tomlplusplus REQUIRED)
# Заголовки toml++ - сторонние: помечаем их SYSTEM, чтобы -Werror/-Wold-style-cast
# не срабатывал на них (аналогично msgpack ниже).
get_target_property(_tomlplusplus_include_dirs tomlplusplus::tomlplusplus INTERFACE_INCLUDE_DIRECTORIES)
if(_tomlplusplus_include_dirs)
    set_target_properties(tomlplusplus::tomlplusplus PROPERTIES
        INTERFACE_SYSTEM_INCLUDE_DIRECTORIES "${_tomlplusplus_include_dirs}"
    )
endif()

# -- msgpack-c (для бинарного source mapping) - статическая линковка --
pkg_check_modules(MSGPACK REQUIRED msgpack-c)
find_library(MSGPACK_STATIC_LIB
    NAMES libmsgpack-c.a msgpack-c.a
    HINTS ${MSGPACK_LIBRARY_DIRS} /usr/local/lib /usr/lib
)
if(NOT MSGPACK_STATIC_LIB)
    message(FATAL_ERROR "Static library libmsgpack-c.a not found")
endif()
message(STATUS "msgpack-c static lib: ${MSGPACK_STATIC_LIB}")

add_library(msgpack-c-static STATIC IMPORTED)
set_target_properties(msgpack-c-static PROPERTIES
    IMPORTED_LOCATION "${MSGPACK_STATIC_LIB}"
    INTERFACE_INCLUDE_DIRECTORIES "${MSGPACK_INCLUDE_DIRS}"
    INTERFACE_SYSTEM_INCLUDE_DIRECTORIES "${MSGPACK_INCLUDE_DIRS}"
)

# -- LLVM (for MD5/ArrayRef utilities) --
list(APPEND CMAKE_PREFIX_PATH "/usr/lib/llvm-${CLANG_VERSION}/lib/cmake")
find_package(LLVM REQUIRED CONFIG)
# Clang libraries and the object linker are needed ONLY by the native LLVM backend facade
# (name mangling via MangleContext; EmitObject -> Link). Enabled with TRUST_BUILD_LLVM_BACKEND;
# LLVM itself stays a build dependency (MD5/ArrayRef/target parser used outside the backend).
if(TRUST_BUILD_LLVM_BACKEND)
    find_package(Clang REQUIRED CONFIG)
    # C driver used as the linker for LLVM-backend objects (stages: EmitObject -> Link).
    find_program(TRUST_LLVM_LINKER NAMES clang-${CLANG_VERSION} clang cc gcc REQUIRED)
else()
    # Left empty: the generated trust/llvm_runtime.h is unused when the backend is not built.
    set(TRUST_LLVM_LINKER "")
endif()

# -- GMP interface target --
add_library(gmp_interface INTERFACE)
target_include_directories(gmp_interface SYSTEM INTERFACE ${GMP_INCLUDE_DIRS})
target_link_libraries(gmp_interface INTERFACE ${GMP_LIBRARIES})

# -- std::execution (P2300) reference implementation (NVIDIA/stdexec) --
# The target C++ standard library does not provide `std::execution` yet, so the project depends on
# the NVIDIA/stdexec reference implementation until it does. Header-only, vendored under contrib/
# (fetched at CONFIGURE time by the CMake mechanism in cmake/vendor_deps.cmake, pinned v0.11.0).
add_library(trust_stdexec INTERFACE)
# Third-party headers: SYSTEM so -Werror/-Wold-style-cast do not fire on them (like toml++/msgpack).
target_include_directories(trust_stdexec SYSTEM INTERFACE "${TRUST_STDEXEC_ROOT}/include")
message(STATUS "stdexec:     ${TRUST_STDEXEC_ROOT}/include (std::execution reference implementation)")

# -- Z3 (optional SMT solver for formal verification) --
if(WITH_SOLVER)
    find_package(Z3 REQUIRED)
    message(STATUS "Z3: ${Z3_VERSION_STRING} at ${Z3_INCLUDE_DIR}")
endif()

# -- ccache (optional compilation cache for repeated/incremental builds) --
# Детекция и настройка launcher'а — в cmake/ccache.cmake (единственный источник логики).
# Кэш живёт в <root>/.cache/ccache (`.cache` уже в .gitignore); отсутствие ccache при
# TRUST_USE_CCACHE=ON — предупреждение, сборка продолжается без кэша.
include(ccache)
trust_ccache_setup()
