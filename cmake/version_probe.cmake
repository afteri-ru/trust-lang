# cmake/version_probe.cmake
# Script-режим (`cmake -P`) вычисления версий из cmake/version.cmake — для поведенческого теста
# (test/build_config). Пишет TRUST_DEB_VERSION в OUT.
#
# Использование:
#   cmake -DOUT=<file> -DPROBE_SOURCE_DIR=<project root> [-DCMAKE_BUILD_TYPE=Release|Debug] \
#         -P cmake/version_probe.cmake
#
# CMAKE_BUILD_TYPE выбирает режим (release|dev) так же, как при configure. version.cmake читает
# VERSION и запускает git относительно CMAKE_CURRENT_SOURCE_DIR, поэтому в script-режиме (где это
# каталог скрипта) переменная перенаправляется на корень проекта до include.

cmake_minimum_required(VERSION 3.28)

if(NOT OUT)
    message(FATAL_ERROR "version_probe.cmake: OUT=<file> is required")
endif()
if(NOT PROBE_SOURCE_DIR)
    message(FATAL_ERROR "version_probe.cmake: PROBE_SOURCE_DIR=<project root> is required")
endif()

set(CMAKE_CURRENT_SOURCE_DIR "${PROBE_SOURCE_DIR}")
include("${PROBE_SOURCE_DIR}/cmake/version.cmake")
file(WRITE "${OUT}" "${TRUST_DEB_VERSION}\n")
