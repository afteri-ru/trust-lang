#pragma once

#include "utils/error.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace trust::utils {

/// Длина UTF-8 последовательности по ведущему байту (`1` — невалидный lead).
inline int utf8SequenceLength(uint8_t lead) noexcept {
    if (lead < 0x80) {
        return 1;
    }
    if ((lead & 0xE0) == 0xC0) {
        return 2;
    }
    if ((lead & 0xF0) == 0xE0) {
        return 3;
    }
    if ((lead & 0xF8) == 0xF0) {
        return 4;
    }
    return 1;
}

/// Байт — continuation-байт UTF-8 (`10xxxxxx`).
inline bool isUtf8ContinuationByte(uint8_t b) noexcept {
    return (b & 0xC0) == 0x80;
}

/// Декодирует ОДИН code point из `[p, end)`; продвигает `p` только при успехе.
/// `nullopt` — невалидная последовательность (p не меняется).
[[nodiscard]] inline std::optional<char32_t> decodeUtf8CodePoint(const char*& p, const char* end) noexcept {
    if (p >= end) {
        return std::nullopt;
    }
    const auto lead = static_cast<uint8_t>(*p);
    if (lead < 0x80) {
        const char32_t cp = static_cast<char32_t>(lead);
        ++p;
        return cp;
    }
    int seq_len = 0;
    char32_t cp = 0;
    if ((lead & 0xE0) == 0xC0) {
        seq_len = 2;
        cp = lead & 0x1F;
    } else if ((lead & 0xF0) == 0xE0) {
        seq_len = 3;
        cp = lead & 0x0F;
    } else if ((lead & 0xF8) == 0xF0) {
        seq_len = 4;
        cp = lead & 0x07;
    } else {
        return std::nullopt;
    }
    if (end - p < seq_len) {
        return std::nullopt;
    }
    for (int i = 1; i < seq_len; ++i) {
        const auto b = static_cast<uint8_t>(p[i]);
        if (!isUtf8ContinuationByte(b)) {
            return std::nullopt;
        }
        cp = (cp << 6) | (b & 0x3F);
    }
    p += seq_len;
    return cp;
}

/// Декодирует code point из `s[offset]`; при ошибке продвигает `offset` на 1 байт и
/// возвращает `0xFFFFFFFF`.
inline uint32_t decodeUtf8At(std::string_view s, size_t& offset) {
    if (offset >= s.size()) {
        return 0xFFFFFFFF;
    }
    const char* p = s.data() + offset;
    const char* end = s.data() + s.size();
    const std::optional<char32_t> cp = decodeUtf8CodePoint(p, end);
    if (!cp.has_value()) {
        offset += 1;
        return 0xFFFFFFFF;
    }
    offset = static_cast<size_t>(p - s.data());
    return static_cast<uint32_t>(*cp);
}

namespace detail {

/// Длина code point в UTF-16 code units: вне BMP (4-байтовый UTF-8) — суррогатная пара.
inline int utf16UnitsOfCodePoint(uint8_t lead) noexcept {
    return lead < 0xF0 ? 1 : 2;
}

} // namespace detail

// ─── UTF-16 ↔ UTF-8 смещения ───
// ЕДИНСТВЕННАЯ реализация конверсии позиций (LSP `character` — UTF-16 code units, смещения в
// буфере — байты UTF-8). Второй такой конверсии в проекте быть не должно: расхождение кодировок
// между сервисами даёт правки, попавшие внутрь UTF-8 последовательности.

/// LSP `character` (UTF-16 units) → байтовый offset внутри строки.
/// Позиция внутри суррогатной пары недопустима — клампится к началу code point.
inline int utf16ToByteOffset(std::string_view line, int utf16_pos) noexcept {
    int b = 0;
    int u = 0;
    const int n = static_cast<int>(line.size());
    while (b < n && u < utf16_pos) {
        const auto lead = static_cast<uint8_t>(line[static_cast<std::size_t>(b)]);
        const int units = detail::utf16UnitsOfCodePoint(lead);
        if (u + units > utf16_pos) {
            break;
        }
        b += utf8SequenceLength(lead);
        u += units;
    }
    return b;
}

/// Байтовый offset внутри строки → LSP `character` (UTF-16 units).
inline int byteOffsetToUtf16(std::string_view line, int byte_offset) noexcept {
    int b = 0;
    int u = 0;
    const int n = static_cast<int>(line.size());
    while (b < byte_offset && b < n) {
        const auto lead = static_cast<uint8_t>(line[static_cast<std::size_t>(b)]);
        u += detail::utf16UnitsOfCodePoint(lead);
        b += utf8SequenceLength(lead);
    }
    return u;
}

} // namespace trust::utils
