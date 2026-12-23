# test/lit/CMakeLists.txt
# LIT output symlinks and CTest registration

# -- LIT output symlinks (one per test subdirectory) --
# Subdirectories are discovered AUTOMATICALLY from the actual test files (.src/.ast),
# so there is no manual directory list to maintain: any newly grouped subdirectory is
# picked up on reconfigure (CONFIGURE_DEPENDS re-runs the glob when test files change).
# Generated Output/.trust directories are excluded from discovery.
if(NOT CMAKE_BINARY_DIR STREQUAL CMAKE_SOURCE_DIR)
    file(GLOB_RECURSE _lit_tests CONFIGURE_DEPENDS
        "${CMAKE_SOURCE_DIR}/test/lit/*.src"
        "${CMAKE_SOURCE_DIR}/test/lit/*.ast"
    )
    set(_lit_dirs)
    foreach(_t IN LISTS _lit_tests)
        get_filename_component(_d "${_t}" DIRECTORY)
        if(NOT _d MATCHES "/Output/" AND NOT _d MATCHES "/\\.trust$")
            list(APPEND _lit_dirs "${_d}")
        endif()
    endforeach()
    list(REMOVE_DUPLICATES _lit_dirs)
    foreach(_d IN LISTS _lit_dirs)
        file(RELATIVE_PATH _rel "${CMAKE_SOURCE_DIR}/test/lit" "${_d}")
        file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/test/lit/Output/${_rel}/Output")
        if(NOT EXISTS "${_d}/Output")
            file(CREATE_LINK
                "${CMAKE_BINARY_DIR}/test/lit/Output/${_rel}/Output"
                "${_d}/Output"
                SYMBOLIC
            )
        endif()
    endforeach()
    if(NOT EXISTS "${CMAKE_SOURCE_DIR}/test/lit/lit.cfg.py")
        file(CREATE_LINK
            ${CMAKE_BINARY_DIR}/test/lit/lit.cfg.py
            ${CMAKE_SOURCE_DIR}/test/lit/lit.cfg.py
            SYMBOLIC
        )
    endif()
endif()

# -- lit tests: ЕДИНСТВЕННЫЙ способ запуска — нативный lit (цель `lit_tests`) --
# Скриптовая цель, а НЕ ctest-тест: ctest перехватывает stdout теста и печатает его только по
# завершении, поэтому нативный параллельный вывод lit (`PASS: ... (N of M)`) не виден во время
# прогона. Цель `lit_tests` запускает lit НАПРЯМУЮ по тому же набору файлов и сохраняет его вывод
# в терминале. Число воркеров — встроенный параллелизм lit (переопределяется LIT_MAX_WORKERS).
# `--timeout` (dest maxIndividualTestTime) — per-test лимит времени: один зависший кейс убивается
# индивидуально, а не весь прогон.
set(TRUST_LIT_TEST_TIMEOUT 120 CACHE STRING "lit: max seconds per individual lit test (0 = no limit)")
add_custom_target(lit_tests
    COMMAND ${LIT_EXECUTABLE} --timeout ${TRUST_LIT_TEST_TIMEOUT} ${CMAKE_SOURCE_DIR}/test/lit
    WORKING_DIRECTORY ${CMAKE_BINARY_DIR}/test/lit
    USES_TERMINAL
    COMMENT "Running lit tests (native lit parallelism, live output)"
)
if(TARGET tensor)
    add_dependencies(lit_tests tensor)
endif()
add_dependencies(lit_tests trustc trust_packages generate_lit_cfg_py)
