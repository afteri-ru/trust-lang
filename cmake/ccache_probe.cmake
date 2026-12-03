# cmake/ccache_probe.cmake
# Script-режим (`cmake -P`) детекции ccache — для поведенческого теста (test/build_config).
# Пишет найденный путь в OUT (пустая строка — кэш выключен / ccache не найден).
#
# Использование:
#   cmake -DOUT=<file> [-DTRUST_USE_CCACHE=ON|OFF] [-DPROBE_SEARCH_PATHS=none|env] \
#         -P cmake/ccache_probe.cmake
#
# PROBE_SEARCH_PATHS управляет путями поиска find_program, чтобы результат не зависел от
# установленного в системе ccache: 'none' — только явные пути (нет), 'env' — только PATH.
# Без этой переменной поиск штатный (как при configure).

cmake_minimum_required(VERSION 3.28)

if(NOT OUT)
    message(FATAL_ERROR "ccache_probe.cmake: OUT=<file> is required")
endif()

if(DEFINED PROBE_SEARCH_PATHS)
    set(CMAKE_FIND_USE_CMAKE_PATH FALSE)
    set(CMAKE_FIND_USE_CMAKE_ENVIRONMENT_PATH FALSE)
    set(CMAKE_FIND_USE_CMAKE_SYSTEM_PATH FALSE)
    if(PROBE_SEARCH_PATHS STREQUAL "env")
        set(CMAKE_FIND_USE_SYSTEM_ENVIRONMENT_PATH TRUE)
    else()
        set(CMAKE_FIND_USE_SYSTEM_ENVIRONMENT_PATH FALSE)
    endif()
endif()

include("${CMAKE_CURRENT_LIST_DIR}/ccache.cmake")
trust_ccache_find(_exe)
file(WRITE "${OUT}" "${_exe}\n")
