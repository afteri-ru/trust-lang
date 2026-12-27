# cmake/build_wrapper.cmake
# Обёртка сборки (`_build/trust-build.sh`) и итоговая конфигурационная сводка.
# Параллелизм — ОДНА политика (cmake/parallelism.cmake): число задач пересчитывается обёрткой
# на каждой сборке (бюджет памяти и cgroup-запас отличаются от configure-времени).

# The job count is recomputed by the generated `trust-build.sh` on every build.
# Configure only reports the current value; trust-build-jobs.txt is written EXCLUSIVELY by
# the wrapper (single writer) — a configure-time copy would be stale between builds.
trust_compute_build_jobs(TRUST_BUILD_JOBS_EFFECTIVE)
# Тестовый параллелизм ctest: независим от бюджета памяти сборки (см. parallelism.cmake).
set(TRUST_TEST_JOBS "" CACHE STRING "ctest -j for tests (default: logical cores)")
trust_compute_test_jobs(TRUST_TEST_JOBS_EFFECTIVE)
configure_file("${CMAKE_SOURCE_DIR}/cmake/trust-build.sh.in" "${CMAKE_BINARY_DIR}/trust-build.sh" @ONLY)
file(CHMOD "${CMAKE_BINARY_DIR}/trust-build.sh"
     PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE GROUP_READ GROUP_EXECUTE WORLD_READ WORLD_EXECUTE)

# -- Configuration display --
message(STATUS "═══════════════════════════════════════════════════")
message(STATUS "Project Configuration:")
message(STATUS "  C++ Compiler: ${CMAKE_CXX_COMPILER}")
message(STATUS "  C Compiler:   ${CMAKE_C_COMPILER}")
message(STATUS "  C++ Standard: ${CMAKE_CXX_STANDARD}")
message(STATUS "  Second CXX:   ${TRUST_SECOND_CXX} (второй компилятор целевой матрицы, [target.executability])")
message(STATUS "  Build Type:   ${CMAKE_BUILD_TYPE}")
message(STATUS "  Build Mode:   ${TRUST_BUILD_MODE} (release|dev)")
message(STATUS "  Build Dir:    ${CMAKE_BINARY_DIR}")
message(STATUS "  Build jobs:   -j${TRUST_BUILD_JOBS_EFFECTIVE} (memory budget ${TRUST_BUILD_MEMORY_BUDGET_MIB} MiB, ${TRUST_BUILD_CORES} cores)")
message(STATUS "  Test jobs:    -j${TRUST_TEST_JOBS_EFFECTIVE} (ctest)")
message(STATUS "  ccache:       ${TRUST_CCACHE_LAUNCHER}")
message(STATUS "  Debug info:   ${TRUST_BUILD_DEBUG_INFO}")
message(STATUS "  lit:          ${LIT_EXECUTABLE}")
message(STATUS "  Flex:         ${FLEX_EXECUTABLE}")
message(STATUS "  nlohmann_json: ${nlohmann_json_VERSION}")
message(STATUS "  tomlplusplus:  ${tomlplusplus_VERSION}")
message(STATUS "  LLVM:         ${LLVM_VERSION}")
message(STATUS "  Version:      ${TRUST_VERSION}")
message(STATUS "  Deb version:  ${TRUST_DEB_VERSION}")

message(STATUS "═══════════════════════════════════════════════════")