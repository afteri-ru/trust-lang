#!/usr/bin/env bash
# test/unit/check_shards.sh <unit_tests_binary> <first_letter>...
#
# Контракт шардирования unit-тестов: первые буквы сьютов, попадающие в фильтры шардов
# (`--gtest_filter`), задают НЕПЕРЕСЕКАЮЩЕЕСЯ покрытие всех сьютов. Проверяется:
#   * каждая буква уникальна (дубль = сьют прогоняется дважды);
#   * каждый сьют начинается с одной из букв (иначе он выпадает из прогона).
# Буквы — переменные _unit_shard_charsN в test/unit/CMakeLists.txt (единственный источник:
# тот же набор формирует фильтры шардов).

set -euo pipefail

UNIT_BIN="$1"
shift

if [[ ! -x "${UNIT_BIN}" ]]; then
    echo "FAIL: unit_tests binary not found or not executable: ${UNIT_BIN}" >&2
    exit 1
fi
if [[ $# -eq 0 ]]; then
    echo "FAIL: no shard first letters given" >&2
    exit 1
fi

# Имена сьютов — строки без ведущего пробела, оканчивающиеся точкой (формат --gtest_list_tests).
mapfile -t suites < <("${UNIT_BIN}" --gtest_list_tests | awk '/^[^ \t].*\.$/ { sub(/\.$/, ""); print }')
if [[ ${#suites[@]} -eq 0 ]]; then
    echo "FAIL: no test suites listed by ${UNIT_BIN} --gtest_list_tests" >&2
    exit 1
fi

declare -A covered
for c in "$@"; do
    if [[ -n "${covered[$c]:-}" ]]; then
        echo "FAIL: first letter '${c}' is listed more than once" >&2
        exit 1
    fi
    covered["$c"]=1
done

missing=0
for s in "${suites[@]}"; do
    c="${s:0:1}"
    if [[ -z "${covered[$c]:-}" ]]; then
        echo "FAIL: suite '${s}' (first letter '${c}') is not covered by any shard" >&2
        missing=1
    fi
done
[[ ${missing} -eq 0 ]] || exit 1

echo "PASS: ${#suites[@]} suites are covered by ${#covered[@]} unique shard first letters"
echo "unit_shards_partition: OK"