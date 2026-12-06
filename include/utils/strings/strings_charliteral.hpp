#pragma once
// Число кодовых ЕДИНИЦ заданной ширины в ТЕЛЕ строкового литерала (без обрамляющих кавычек).
// Единственный источник подсчёта для правила «односимвольный литерал → элемент-`Char`»: семантика
// (коэрция в месте использования) и кодоген (выбор симв. литерала) читают его. Разбор escape —
// ЦЕНТРАЛИЗОВАННЫЙ (`parseCppStringEscape`), здесь только width-aware сборка единиц.
//
// Подсчёт различает семантику C++/Trust:
//   * сырой байт источника — UTF-8: narrow — один байт = одна единица (многобайтовый = несколько);
//     для 16/32 — декодируется в кодовую точку (1 единица; вне BMP для 16 — суррогатная пара);
//   * `\xNN`/`\ooo` — ОДНА единица значения (narrow = один байт), не UTF-8-последовательность;
//   * `\uXXXX`/`\Uhhhhhhhh` — кодовая точка (в narrow кодируется UTF-8 → несколько байт).

#include "utils/strings/strings_escape.hpp"
#include "utils/strings/strings_utf8.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

namespace trust::utils {

/// Длина UTF-8 представления кодовой точки в байтах (для 8-битных единиц).
[[nodiscard]] inline int utf8BytesOfCodePoint(char32_t cp) noexcept {
    if (cp < 0x80) {
        return 1;
    }
    if (cp < 0x800) {
        return 2;
    }
    if (cp < 0x10000) {
        return 3;
    }
    return 4;
}

/// Число кодовых единиц шириной `codeUnitBits` (8/16/32) в теле литерала. nullopt — невалидная
/// escape/UTF-8 последовательность (литерал не классифицируется; тихого fallback нет).
[[nodiscard]] inline std::optional<std::size_t> stringLiteralUnitCount(std::string_view body, unsigned codeUnitBits) {
    const char* const base = body.data();
    const char* const end = base + body.size();
    std::size_t units = 0;
    // Кодовая точка: narrow кодируется UTF-8 (несколько байт), 16 — суррогатная пара вне BMP, 32 — одна.
    const auto addCodePoint = [&](uint32_t cp) {
        if (codeUnitBits <= 8) {
            units += static_cast<std::size_t>(utf8BytesOfCodePoint(static_cast<char32_t>(cp)));
        } else if (codeUnitBits == 16) {
            units += (cp < 0x10000) ? 1 : 2;
        } else {
            units += 1;
        }
    };
    // Числовая escape (`\ooo`/`\xhh`) — ОДНА единица значения (не UTF-8-последовательность).
    const auto addNumericUnit = [&](uint32_t v) {
        if (codeUnitBits <= 8) {
            units += 1;
        } else if (codeUnitBits == 16) {
            units += (v < 0x10000) ? 1 : 2;
        } else {
            units += 1;
        }
    };
    std::size_t i = 0;
    while (i < body.size()) {
        if (body[i] != '\\') {
            if (codeUnitBits <= 8) {
                units += 1; // сырой байт (UTF-8) — одна 8-битная единица
                ++i;
                continue;
            }
            const char* p = base + i;
            const std::optional<char32_t> cp = decodeUtf8CodePoint(p, end);
            if (!cp.has_value()) {
                return std::nullopt;
            }
            addCodePoint(static_cast<uint32_t>(*cp));
            i = static_cast<std::size_t>(p - base);
            continue;
        }
        const std::optional<CppStringEscape> esc = parseCppStringEscape(body, i);
        if (!esc.has_value()) {
            return std::nullopt;
        }
        if (esc->kind == CppStringEscape::Kind::kNumeric) {
            addNumericUnit(esc->value);
        } else {
            addCodePoint(esc->value);
        }
        i = esc->next;
    }
    return units;
}

} // namespace trust::utils