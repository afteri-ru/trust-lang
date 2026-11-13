#!/usr/bin/env bash
# test/build_config/selftest.sh <source_dir> <cmake_bin> <test_guard>
#
# Контракт конфигурационных хелперов сборки:
#
# Детекция ccache (cmake/ccache.cmake + cmake/ccache_probe.cmake):
#   * TRUST_USE_CCACHE=ON и ccache отсутствует -> CMake Warning, launcher пуст (сборка без кэша);
#   * ccache найден -> предупреждения нет, launcher = путь к ccache;
#   * TRUST_USE_CCACHE=OFF -> детекция не выполняется, предупреждения нет.
#
# Per-test guard (cmake/test_guard.sh):
#   * лимит памяти: аллокация выше предела завершается ошибкой, а не OOM хоста;
#   * лимит времени: зависшая команда убивается (rc 124) без задержек.
#
# Пути поиска ccache управляются через PROBE_SEARCH_PATHS, чтобы результат не зависел от
# установленного в системе ccache (см. cmake/ccache_probe.cmake): 'none' — без путей, 'env' — только PATH.

set -euo pipefail

SOURCE_DIR="$1"
CMAKE_BIN="$2"
GUARD="$3"
PROBE="${SOURCE_DIR}/cmake/ccache_probe.cmake"

tmp="$(mktemp -d)"
trap 'rm -rf "${tmp}"' EXIT

fail() {
    echo "FAIL: $*" >&2
    exit 1
}

empty_bin="${tmp}/empty-bin"
fake_bin="${tmp}/fake-bin"
mkdir -p "${empty_bin}" "${fake_bin}"
printf '#!/bin/sh\nexit 0\n' > "${fake_bin}/ccache"
chmod +x "${fake_bin}/ccache"

out="${tmp}/out.txt"

# 1) ccache отсутствует: предупреждение, launcher пуст.
PATH="${empty_bin}" "${CMAKE_BIN}" -DOUT="${out}" -DPROBE_SEARCH_PATHS=none \
    -P "${PROBE}" >"${tmp}/absent.out" 2>&1
grep -qi 'warning' "${tmp}/absent.out" || fail "no warning when ccache is missing: $(cat "${tmp}/absent.out")"
[[ -z "$(tr -d '[:space:]' < "${out}")" ]] || fail "launcher must be empty when ccache is missing"
echo "PASS: warning when ccache is missing"

# 2) ccache найден: без предупреждения, launcher = путь.
PATH="${fake_bin}" "${CMAKE_BIN}" -DOUT="${out}" -DPROBE_SEARCH_PATHS=env \
    -P "${PROBE}" >"${tmp}/present.out" 2>&1
if grep -qi 'warning' "${tmp}/present.out"; then
    fail "unexpected warning when ccache is present: $(cat "${tmp}/present.out")"
fi
[[ "$(tr -d '[:space:]' < "${out}")" == "${fake_bin}/ccache" ]] || fail "launcher must point to ccache"
echo "PASS: no warning and launcher set when ccache is present"

# 3) кэш выключен: детекции нет, предупреждения нет.
PATH="${empty_bin}" "${CMAKE_BIN}" -DOUT="${out}" -DTRUST_USE_CCACHE=OFF \
    -P "${PROBE}" >"${tmp}/off.out" 2>&1
if grep -qi 'warning' "${tmp}/off.out"; then
    fail "unexpected warning when TRUST_USE_CCACHE=OFF"
fi
[[ -z "$(tr -d '[:space:]' < "${out}")" ]] || fail "launcher must be empty when ccache is disabled"
echo "PASS: disabled ccache -> no detection, no warning"

# -- Per-test guard: жёсткие лимиты времени и памяти --
[[ -x "${GUARD}" ]] || fail "test guard not found or not executable: ${GUARD}"
command -v python3 >/dev/null 2>&1 || fail "python3 is required to exercise the guard memory limit"

# 4) Лимит памяти: аллокация выше предела должна упасть (MemoryError), не дойдя до OOM хоста.
if "${GUARD}" 32 20 5 python3 -c 'bytearray(256 * 1024 * 1024)' >/dev/null 2>&1; then
    fail "memory limit did not stop an oversized allocation"
fi
echo "PASS: memory limit stops an oversized allocation"

# 5) Лимит времени: зависшая команда убивается (rc 124) сразу, а не по внешнему таймауту.
start=$(date +%s)
set +e
"${GUARD}" 0 1 1 sleep 30 >/dev/null 2>&1
rc=$?
set -e
elapsed=$(( $(date +%s) - start ))
[[ ${rc} -eq 124 ]] || fail "expected timeout rc 124, got ${rc}"
[[ ${elapsed} -le 10 ]] || fail "time limit did not kill the command promptly (${elapsed}s)"
echo "PASS: time limit kills a hanging command"

echo "build_config_tests: OK"