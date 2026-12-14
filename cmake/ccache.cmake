# cmake/ccache.cmake
# Детекция и настройка ccache как launcher'а компилятора — ЕДИНСТВЕННОЕ место этой логики.
#
# Почему обёртка, а не `set(ENV{CCACHE_*})`: переменные окружения, выставленные при configure,
# живут до конца configure-процесса и не долетают до сборки (make -> cmake --build -> компилятор).
# Сгенерированный wrapper задаёт CCACHE_* в момент компиляции (см. ccache-wrapper.sh.in).
#
# Отсутствие ccache при TRUST_USE_CCACHE=ON — ПРЕДУПРЕЖДЕНИЕ, а не ошибка: сборка остаётся
# работоспособной, только без кэша (медленнее на повторных сборках).
#
# Script-режим для поведенческого теста: cmake/ccache_probe.cmake (cmake -P).

include_guard(GLOBAL)

option(TRUST_USE_CCACHE "Cache compilation through ccache (if available)" ON)
set(TRUST_CCACHE_MAXSIZE "20G" CACHE STRING "ccache: maximum cache size (see ccache -x)")

# trust_ccache_find(<out_exe>): путь к ccache или пустая строка (кэш выключен / ccache не найден).
function(trust_ccache_find _out)
    set(${_out} "" PARENT_SCOPE)
    if(NOT TRUST_USE_CCACHE)
        return()
    endif()
    find_program(_trust_ccache_executable NAMES ccache)
    if(_trust_ccache_executable)
        set(${_out} "${_trust_ccache_executable}" PARENT_SCOPE)
    else()
        message(WARNING
            "ccache не найден в PATH, хотя TRUST_USE_CCACHE=ON — сборка идёт БЕЗ кэша компиляции "
            "(повторные сборки медленнее). Установите ccache или отключите кэш: -DTRUST_USE_CCACHE=OFF")
    endif()
endfunction()

# trust_ccache_setup(): настроить launcher'ы компилятора. Выставляет в caller scope
# TRUST_CCACHE_LAUNCHER (для сводки конфигурации) и CMAKE_{C,CXX}_COMPILER_LAUNCHER.
function(trust_ccache_setup)
    set(TRUST_CCACHE_LAUNCHER "off" PARENT_SCOPE)
    trust_ccache_find(_exe)
    if(_exe STREQUAL "")
        return()
    endif()

    set(TRUST_CCACHE_EXECUTABLE "${_exe}")
    # Путь ccache нужен не только launcher'у сборки компилятора, но и запеканию в компилятор
    # (trust/default_ccache.h → generated-build). Детекция остаётся единственной — здесь.
    set(TRUST_CCACHE_EXECUTABLE "${_exe}" PARENT_SCOPE)
    set(TRUST_CCACHE_DIR "${CMAKE_SOURCE_DIR}/.cache/ccache")
    file(MAKE_DIRECTORY "${TRUST_CCACHE_DIR}")
    configure_file(
        "${CMAKE_CURRENT_LIST_DIR}/ccache-wrapper.sh.in"
        "${CMAKE_BINARY_DIR}/ccache-wrapper.sh"
        @ONLY
    )
    file(CHMOD "${CMAKE_BINARY_DIR}/ccache-wrapper.sh"
         PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE GROUP_READ GROUP_EXECUTE WORLD_READ WORLD_EXECUTE)

    set(TRUST_CCACHE_LAUNCHER "${TRUST_CCACHE_DIR} (max ${TRUST_CCACHE_MAXSIZE})" PARENT_SCOPE)
    set(CMAKE_CXX_COMPILER_LAUNCHER "${CMAKE_BINARY_DIR}/ccache-wrapper.sh" PARENT_SCOPE)
    set(CMAKE_C_COMPILER_LAUNCHER "${CMAKE_BINARY_DIR}/ccache-wrapper.sh" PARENT_SCOPE)
    message(STATUS "ccache: ${_exe} -> ${TRUST_CCACHE_DIR} (max ${TRUST_CCACHE_MAXSIZE})")
endfunction()
