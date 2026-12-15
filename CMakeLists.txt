# ═══════════════════════════════════════════════════════════════════════
#  Build System — краткая справка
#  Соглашения о путях, манифесте компонента, публичном API и PCH проверяются
#  автоматически (trust_component + cmake/check_*.cmake), поэтому здесь их нет.
# ═══════════════════════════════════════════════════════════════════════
#
#  конфигурация:  cmake -B _build -G "Unix Makefiles" [-D<OPT>=...]
#  сборка/тесты:  _build/trust-build.sh | timeout 900 _build/trust-build.sh --target run_tests
#  фон:           _build/trust-build.sh --background <name> [args...],
#                 затем ОДИН вызов --wait <name> (разные интервалы внутри);
#                 файлы сеанса — <build>/.trust-build/<name>.{pid,status,log}
#  параллелизм:   политика в cmake/parallelism.cmake; -j вручную НЕ передаётся
#  компоненты:    include/<component>/CMakeLists.txt = trust_component(...) (манифест)
#  опции:         project_options — WITH_SOLVER, TRUST_BUILD_LLVM_BACKEND, TRUST_BUILD_SMT_BACKEND
#                 (native backends as runtime plugins, default OFF), TRUST_BUILD_VSIX, TRUST_BUILD_DAP,
#                 TRUST_BUILD_PACKAGE, TRUST_SECOND_CXX (g++|none), TRUST_ENABLE_TRACE,
#                 TRUST_BUILD_DEBUG_INFO (fine|gmlt|none);
#                 ccache — TRUST_USE_CCACHE, TRUST_CCACHE_MAXSIZE;
#                 parallelism — TRUST_BUILD_MEMORY_RESERVE_MIB / _PER_JOB_MIB, TRUST_BUILD_JOBS;
#                 build_wrapper — TRUST_TEST_JOBS (ctest -j, default cores);
#                 test — TRUST_TEST_MEMORY_LIMIT_MIB / TRUST_TEST_KILL_AFTER_SEC (per-test пределы);
#                 testing — TRUST_REFACTOR_SKIP_TESTS (временный, default OFF);
#                 lit — TRUST_LIT_FULL (тяжёлый lit-хвост нативных сборок: dev default OFF = быстрый
#                 прогон, тяжёлые UNSUPPORTED; release default ON = полный, выключать запрещено);
#                 тесты — TRUST_LIT_TEST_TIMEOUT, TRUST_UNIT_SHARDS / TRUST_UNIT_SINGLE / TRUST_GTEST_SEED,
#                 EXAMPLES_PARALLEL
#  бэкенды:       runtime-плагины (cmake/backend_targets.cmake) — libtrust-cpp/llvm/smt.so в <build>/backends/;
#                 загрузка — pipeline/backend_loader.hpp::loadBackendPlugins() до первого Context
#  env обёртки:   TRUST_BUILD_STATUS_DIR (каталог статуса), TRUST_BUILD_LOCK_FILE (вложенные вызовы)
#  линковка:      lld при наличии (CMAKE_EXE/SHARED_LINKER_FLAGS += -fuse-ld), иначе системный bfd
#
# ═══════════════════════════════════════════════════════════════════════

cmake_minimum_required(VERSION 3.28)

# -- Compilers --
set(CLANG_VERSION 23)
set(CMAKE_C_COMPILER clang-${CLANG_VERSION} CACHE FILEPATH "" FORCE)
set(CMAKE_CXX_COMPILER clang++-${CLANG_VERSION} CACHE FILEPATH "" FORCE)

project(trust-lang LANGUAGES C CXX)

# -- Common paths --
# PROJECT_INCLUDE_DIR / TRUST_SRC_DIR — пути проекта. НЕ переопределяем встроенные
# переменные CMake (PROJECT_SOURCE_DIR принадлежит project() и указывает на корень проекта).
set(PROJECT_INCLUDE_DIR "${CMAKE_SOURCE_DIR}/include")
set(TRUST_SRC_DIR "${CMAKE_SOURCE_DIR}/src")

# -- Module path & version module --
# CMAKE_MODULE_PATH must be set before any include(<cmake module>). cmake/version.cmake is
# included BEFORE the options below because option defaults (TRUST_BUILD_PACKAGE /
# TRUST_BUILD_VSIX) depend on the effective build mode computed there - the SINGLE source of
# truth for TRUST_BUILD_MODE (release == CMAKE_BUILD_TYPE=Release; Debug / unset => dev).
list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")
include(version)
include(release_checks)

# TRUST_IS_RELEASE is defined in cmake/version.cmake — the single source of truth for the mode.
# Release-consistency gate (configuration time): a release build embeds the clean release
# number, so it is allowed only on a release branch with HEAD exactly on the ANNOTATED release
# tag, a fully clean tree and a matching CHANGELOG entry. Runs only for CMAKE_BUILD_TYPE=Release.
if(TRUST_IS_RELEASE)
    trust_check_release_consistency()
endif()

# -- Build environment: tools/libraries, flags, options --
# vendor_deps — vendored heavy deps (libtorch variants + stdexec) fetch targets and the variant
#   table (single owner of the variant set); declared BEFORE dependencies/options which reference it;
# dependencies — required tools/libraries (its findings are used by compiler_flags/options);
# compiler_flags — global settings + strict flags + interface include targets;
# project_options — build options (WITH_SOLVER/artifacts), target matrix, tracing.
include(vendor_deps)
include(dependencies)
include(compiler_flags)
include(project_options)
include(backend_targets)

# -- Build helpers --
# generate_files/generate_parsers/embed_assets — generated sources and embedded assets;
# package — distribution artifact registration; component — trust_component()/manifest checks;
# parallelism — single parallel-job policy; test — trust_add_test_suite().
include(generate_files)
include(embed_assets)
include(generate_parsers)
include(package)
include(component)
include(parallelism)
include(test)

# -- Build wrapper (trust-build.sh) and configuration summary --
include(build_wrapper)

# -- Components, driver executable, packages, tests --
include(components)
# plugin_artifacts — prune orphaned plugin artifacts (stale series / removed plugins) from the build
# tree; needs all plugin targets, so it comes AFTER components.
include(plugin_artifacts)
include(testing)

