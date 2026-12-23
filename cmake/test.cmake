# cmake/test.cmake
# Регистрация CTest-суитов: обязательный TIMEOUT, рабочий каталог, фикстуры порядка и жёсткие
# per-test лимиты времени/памяти задаются в одном месте.
#
# trust_add_test_suite(<name>
#     TIMEOUT <sec>                       # обязателен: тесты без лимита запрещены
#     [WORKING_DIRECTORY <dir>]
#     [FIXTURES_REQUIRED <fixtures>] [FIXTURES_SETUP <fixtures>]
#     [LABELS <label...>]
#     [RUN_SERIAL]
#     COMMAND <cmd...>)                   # COMMAND идёт последним
#
# TRUST_SUITE_FIXTURES — фикстуры, которые поднимает каждая ранняя (unit/lit/vscode) suite,
# чтобы поздние стадии (examples/integration/package) шли только после них.
#
# Защита теста НЕ является бюджетом памяти: отсюда не выводится число параллельных тестов
# (ctest -j задаёт TRUST_TEST_JOBS, по умолчанию — ядра; lit — своим встроенным параллелизмом).
# Лимиты — страховка от аварии/утечки/зависания ОДНОГО теста (OOM/зависание хоста).

include_guard(GLOBAL)

set(TRUST_SUITE_FIXTURES "examples_deps;package_deps")

# -- Жёсткие per-test пределы --
# 0 — соответствующий лимит отключён. Значения — статичные страховочные пределы, НЕ бюджет:
# отсюда не вычисляется ни `ctest -j`, ни число воркеров lit (см. cmake/parallelism.cmake).
# 16384 MiB: шард unit_tests с libtorch (torch-маппинги + glibc-арены потоков) на многоядерном
# хосте достигает ~9.2 GiB виртуального адресного пространства; 6 GiB убивал легитимный шард
# (Memory allocation failure / terminate при создании потока) — предохранитель обязан быть выше.
set(TRUST_TEST_MEMORY_LIMIT_MIB "16384" CACHE STRING "hard RLIMIT_AS ceiling per test process tree (MiB; 0 = off)")
set(TRUST_TEST_KILL_AFTER_SEC "10" CACHE STRING "seconds between SIGTERM and SIGKILL for a timed-out test")

file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/cmake")
configure_file(
    "${CMAKE_CURRENT_LIST_DIR}/test_guard.sh.in"
    "${CMAKE_BINARY_DIR}/cmake/test_guard.sh"
    @ONLY
)
file(CHMOD "${CMAKE_BINARY_DIR}/cmake/test_guard.sh"
     PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE GROUP_READ GROUP_EXECUTE WORLD_READ WORLD_EXECUTE)
set(TRUST_TEST_GUARD "${CMAKE_BINARY_DIR}/cmake/test_guard.sh")

function(trust_add_test_suite _name)
    cmake_parse_arguments(T "RUN_SERIAL"
        "TIMEOUT;WORKING_DIRECTORY;FIXTURES_REQUIRED;FIXTURES_SETUP"
        "COMMAND;LABELS" ${ARGN})

    if(NOT T_COMMAND)
        message(FATAL_ERROR "trust_add_test_suite(${_name}): COMMAND is required")
    endif()
    if(NOT T_TIMEOUT)
        message(FATAL_ERROR "trust_add_test_suite(${_name}): TIMEOUT is required (tests must never run unbounded)")
    endif()
    # Каждый тест запускается через guard: лимит времени (SIGKILL по истечении) и лимит памяти
    # на процессное дерево. Свойства CTest (TIMEOUT/fixtures/labels) остаются прежними.
    add_test(NAME ${_name} COMMAND
        "${TRUST_TEST_GUARD}"
        "${TRUST_TEST_MEMORY_LIMIT_MIB}" "${T_TIMEOUT}" "${TRUST_TEST_KILL_AFTER_SEC}"
        ${T_COMMAND})

    set(_props TIMEOUT "${T_TIMEOUT}")
    if(T_WORKING_DIRECTORY)
        list(APPEND _props WORKING_DIRECTORY "${T_WORKING_DIRECTORY}")
    endif()
    if(T_FIXTURES_REQUIRED)
        list(APPEND _props FIXTURES_REQUIRED "${T_FIXTURES_REQUIRED}")
    endif()
    if(T_FIXTURES_SETUP)
        list(APPEND _props FIXTURES_SETUP "${T_FIXTURES_SETUP}")
    endif()
    if(T_LABELS)
        list(APPEND _props LABELS "${T_LABELS}")
    endif()
    if(T_RUN_SERIAL)
        list(APPEND _props RUN_SERIAL TRUE)
    endif()
    set_tests_properties(${_name} PROPERTIES ${_props})
endfunction()
