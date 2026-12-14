#!/usr/bin/env bash
# TL-012: гейт канона атрибутов в примерах руководства.
# Компилирует каждый пример из TRUST_MANUAL_EXAMPLE_RELPATHS (единственный источник перечня —
# cmake/manual.cmake) и проверяет, что НЕТ диагностики «missing '@' sigil» (пример записан не по
# канону `@[name@]`). Это ПОВЕДЕНЧЕСКАЯ проверка (наличие/отсутствие диагностики), а не поиск
# подстроки по исходному тексту и не счётчик (AGENTS §15/§16).
set -u
root="$1"
trust="$2"
list="$(mktemp)"
sed -n '/TRUST_MANUAL_EXAMPLE_RELPATHS/,/^)/p' "$root/cmake/manual.cmake" \
    | grep -oE 'test/lit/[^ )]+\.src' | sort -u > "$list"
rc=0
while read -r rel; do
    out="$("$trust" -q --emit-cpp "$root/$rel" 2>&1)"
    if grep -qF "missing '@' sigil" <<<"$out"; then
        echo "NON-CANON attribute form in manual example: $rel"
        rc=1
    fi
done < "$list"
rm -f "$list"
exit $rc
