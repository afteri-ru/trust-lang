# test/trust_import/CMakeLists.txt
# Unit and integration tests for the trust_import component (Clang-based importer).
if(TRUST_BUILD_IMPORT_TOOL AND TARGET trust_import_lib AND TARGET trust-import)
    add_executable(trust_import_tests trust_import_test.cpp)
    target_link_libraries(trust_import_tests PRIVATE trust_import_lib GTest::gtest_main Threads::Threads)
    target_include_directories(trust_import_tests PRIVATE "${PROJECT_INCLUDE_DIR}")
    target_compile_options(trust_import_tests PRIVATE
        -Wall -Wextra -Wpedantic -Werror -Wno-unused-result
    )
    trust_add_test_suite(trust_import_unit
        TIMEOUT 300
        LABELS trust_import
        COMMAND $<TARGET_FILE:trust_import_tests>
    )
    trust_add_test_suite(trust_import_integration
        TIMEOUT 900
        LABELS trust_import
        COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/run_integration.sh
            $<TARGET_FILE:trust-import>
            ${CMAKE_CURRENT_BINARY_DIR}/integration
            ${CMAKE_CURRENT_SOURCE_DIR}/data
            $<TARGET_FILE:trustc>
    )
endif()
