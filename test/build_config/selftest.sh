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
PRUNE="${4:-}"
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

# -- Debian package version (cmake/version.cmake, via cmake/version_probe.cmake): --
#   * release -> clean release number (no build marker) — the release file name stays version-only;
#   * dev     -> "X.Y.Z~<date>.<hash>", distinct AND sorting BELOW the release (Debian '~').
PROBE_VERSION="${SOURCE_DIR}/cmake/version_probe.cmake"
[[ -f "${PROBE_VERSION}" ]] || fail "version probe not found: ${PROBE_VERSION}"
SHORT="$(tr -d '[:space:]' < "${SOURCE_DIR}/VERSION")"
[[ -n "${SHORT}" ]] || fail "could not read the release number from ${SOURCE_DIR}/VERSION"

rel_out="${tmp}/debver-release.txt"
"${CMAKE_BIN}" -DOUT="${rel_out}" -DPROBE_SOURCE_DIR="${SOURCE_DIR}" -DCMAKE_BUILD_TYPE=Release \
    -P "${PROBE_VERSION}" >"${tmp}/debver-release.log" 2>&1 \
    || fail "release probe failed: $(cat "${tmp}/debver-release.log")"
rel="$(tr -d '[:space:]' < "${rel_out}")"
[[ "${rel}" == "${SHORT}" ]] || fail "release TRUST_DEB_VERSION must be the clean release number, got '${rel}'"
echo "PASS: release deb version is clean (${rel})"

dev_out="${tmp}/debver-dev.txt"
"${CMAKE_BIN}" -DOUT="${dev_out}" -DPROBE_SOURCE_DIR="${SOURCE_DIR}" -DCMAKE_BUILD_TYPE=Debug \
    -P "${PROBE_VERSION}" >"${tmp}/debver-dev.log" 2>&1 \
    || fail "dev probe failed: $(cat "${tmp}/debver-dev.log")"
dev="$(tr -d '[:space:]' < "${dev_out}")"
[[ "${dev}" != "${SHORT}" ]] || fail "dev TRUST_DEB_VERSION must differ from the clean release number"
# <X.Y.Z>~<YYYYMMDD>.<hash>
[[ "${dev}" =~ ^[0-9]+\.[0-9]+\.[0-9]+~[0-9]{8}\.[A-Za-z0-9]+$ ]] \
    || fail "dev TRUST_DEB_VERSION has an unexpected form: '${dev}'"
echo "PASS: dev deb version is distinct (${dev})"
# Debian ordering: the '~' form sorts BELOW the plain release (only on hosts with dpkg).
if command -v dpkg >/dev/null 2>&1; then
    dpkg --compare-versions "${dev}" lt "${SHORT}" \
        || fail "dev deb version '${dev}' must sort below the release '${SHORT}' (Debian '~')"
    echo "PASS: dev deb version sorts below the release"
else
    echo "SKIP: 'dpkg' not available, ordering check skipped"
fi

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

# -- Heavy-phase gate: подстановка `%run-if-full` (forms mirror test/lit/lit.cfg.py.in) --
# ON = `eval` (выполняет команду в ТЕКУЩЕЙ оболочке, видит shell-переменные вроде TD);
# OFF = notice + `:` (no-op, rc 0). RUN-строки lit идут одной оболочкой, поэтому это критично.
ON_FORM='eval'
OFF_FORM='echo "SKIP heavy part: TRUST_LIT_FULL=OFF" >&2; :'
if ! on_out="$(TD=see sh -c "{ $ON_FORM 'echo TD=\$TD'; }" 2>/dev/null)"; then
    fail "heavy gate ON form (eval) failed"
fi
echo "${on_out}" | grep -q 'TD=see' || fail "heavy gate ON must run in the current shell (see shell var TD)"
echo "PASS: heavy gate ON executes in the current shell (shell vars visible)"

if ! off_out="$(TD=see sh -c "{ $OFF_FORM 'echo TD=\$TD'; }" 2>&1 >/dev/null)"; then
    fail "heavy gate OFF form must return success"
fi
echo "${off_out}" | grep -q 'SKIP heavy part' || fail "heavy gate OFF must print the skip notice"
if echo "${off_out}" | grep -q 'TD=see'; then
    fail "heavy gate OFF must NOT run the command"
fi
echo "PASS: heavy gate OFF skips the command (notice, rc 0)"

# -- Prune orphaned plugin artifacts (cmake/prune_plugin_artifacts.cmake) --
# The build tree must hold ONLY the current plugin set: a leftover from a previous release series or
# a removed backend/variant (orphan) would otherwise be picked up when packaging globs libtrust-*.
[[ -f "${PRUNE}" ]] || fail "prune script not found: ${PRUNE}"
bd="${tmp}/prune-backends"
pd="${tmp}/prune-root"
mkdir -p "${bd}" "${pd}"
# current set (kept): versioned artifact + versionless dlopen symlink
: > "${bd}/libtrust-cpp-0.so"
ln -s libtrust-cpp-0.so "${bd}/libtrust-cpp.so"
: > "${pd}/libtrust-tensor-torch-cpu-0.so"
ln -s libtrust-tensor-torch-cpu-0.so "${pd}/libtrust-tensor-torch-cpu.so"
# orphans (removed): stale series, removed backend, legacy naming
: > "${bd}/libtrust-cpp-2.so"
: > "${bd}/libtrust-llvm-2.so"
: > "${pd}/libtrust-tensor-torch-cpu-2.so"
: > "${pd}/libtrust_tensor_torch_cpu.so.0.7.0"
"${CMAKE_BIN}" \
    -DPRUNE_BACKENDS_DIR="${bd}" -DPRUNE_PROVIDERS_DIR="${pd}" \
    -DPRUNE_KEEP_BACKENDS='libtrust-cpp-0.so;libtrust-cpp.so' \
    -DPRUNE_KEEP_PROVIDERS='libtrust-tensor-torch-cpu-0.so;libtrust-tensor-torch-cpu.so' \
    -P "${PRUNE}" >"${tmp}/prune.log" 2>&1 || fail "prune script failed: $(cat "${tmp}/prune.log")"
[[ -f "${bd}/libtrust-cpp-0.so" ]] || fail "prune removed a current backend artifact"
[[ -e "${bd}/libtrust-cpp.so" ]] || fail "prune removed the versionless backend symlink"
[[ ! -e "${bd}/libtrust-cpp-2.so" ]] || fail "prune kept a stale-series backend artifact"
[[ ! -e "${bd}/libtrust-llvm-2.so" ]] || fail "prune kept a removed-backend artifact"
[[ -f "${pd}/libtrust-tensor-torch-cpu-0.so" ]] || fail "prune removed a current provider artifact"
[[ ! -e "${pd}/libtrust-tensor-torch-cpu-2.so" ]] || fail "prune kept a stale-series provider artifact"
[[ ! -e "${pd}/libtrust_tensor_torch_cpu.so.0.7.0" ]] || fail "prune kept a legacy-named provider artifact"
echo "PASS: prune removes orphans and keeps the current plugin set"

# -- trust_component_verify_sources: TU выключенного компонента обязаны быть заявлены -------------
# Условный компонент при опции-гейте OFF не объявляет trust_component (например, trust_import при
# TRUST_BUILD_IMPORT_TOOL=OFF), но его TU остаются в дереве: без trust_claim_sources конфигурация
# падает на «ничьих» исходниках. Проверяем оба исхода механизма.
verify_src="${tmp}/verify_sources_fixture"
mkdir -p "${verify_src}/demo"
: > "${verify_src}/demo/impl.cpp"
cat > "${tmp}/verify_sources.cmake" <<'EOF'
if(NOT FIXTURE_SRC_DIR OR NOT SOURCE_DIR)
    message(FATAL_ERROR "FIXTURE_SRC_DIR/SOURCE_DIR are required")
endif()
set(TRUST_SRC_DIR "${FIXTURE_SRC_DIR}")
list(APPEND CMAKE_MODULE_PATH "${SOURCE_DIR}/cmake")
include("${SOURCE_DIR}/cmake/component.cmake")
if(CLAIM_SOURCES)
    trust_claim_sources(demo/impl.cpp)
endif()
trust_component_verify_sources()
EOF

set +e
"${CMAKE_BIN}" -DSOURCE_DIR="${SOURCE_DIR}" -DFIXTURE_SRC_DIR="${verify_src}" \
    -DCLAIM_SOURCES=OFF -P "${tmp}/verify_sources.cmake" >"${tmp}/verify_unclaimed.log" 2>&1
rc=$?
set -e
[[ ${rc} -ne 0 ]] || fail "verify_sources accepted an unclaimed component TU"
grep -q 'не зарегистрированы' "${tmp}/verify_unclaimed.log" \
    || fail "verify_sources did not report the unclaimed TU: $(cat "${tmp}/verify_unclaimed.log")"
echo "PASS: unclaimed component TU fails verify_sources"

"${CMAKE_BIN}" -DSOURCE_DIR="${SOURCE_DIR}" -DFIXTURE_SRC_DIR="${verify_src}" \
    -DCLAIM_SOURCES=ON -P "${tmp}/verify_sources.cmake" >"${tmp}/verify_claimed.log" 2>&1 \
    || fail "verify_sources rejected a claimed component TU: $(cat "${tmp}/verify_claimed.log")"
grep -q 'trust_component_verify_sources: OK' "${tmp}/verify_claimed.log" \
    || fail "verify_sources did not confirm the claimed TU: $(cat "${tmp}/verify_claimed.log")"
echo "PASS: claimed component TU passes verify_sources"

echo "build_config_tests: OK"