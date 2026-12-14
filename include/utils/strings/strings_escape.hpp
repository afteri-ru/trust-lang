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

/// Разобранная escape-последовательность тела литерала — ЦЕНТРАЛИЗОВАННЫЙ разбор (единый владелец
/// таблицы escape): сборка байтов (`unescapeCppString`) и подсчёт кодовых единиц
/// (`utils/strings/strings_charliteral.hpp`) читают ОДИН решатель, а не каждый свою копию switch.
struct CppStringEscape {
    enum class Kind {
        kSimple,   ///< `\n` `\t` `\\` `\"` `\'` `\?` `\a` `\b` `\f` `\v` — одно значение-символ.
        kNumeric,  ///< `\ooo` / `\xhh…` — ЧИСЛОВАЯ единица значения (в narrow — один байт).
        kCodePoint ///< `\uXXXX` / `\Uhhhhhhhh` — кодовая точка (в narrow кодируется UTF-8).
    };
    Kind kind;
    uint32_t value;
    std::size_t next; ///< индекс символа ПОСЛЕ последовательности.
};

/// Дописать кодовую точку в UTF-8 (для `\u`/`\U` в байтовом декодере).
inline void appendUtf8CodePoint(std::string& out, uint32_t cp) {
    if (cp < 0x80) {
        out += static_cast<char>(cp);
    } else if (cp < 0x800) {
        out += static_cast<char>(0xC0 | (cp >> 6));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        out += static_cast<char>(0xE0 | (cp >> 12));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else {
        out += static_cast<char>(0xF0 | (cp >> 18));
        out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    }
}

/// Разобрать ОДНУ escape-последовательность, начинающуюся в `s[pos]` (`s[pos] == '\\'`).
/// nullopt — не-backslash, оборванная или невалидная (неизвестная) последовательность. Невалидность
/// трактуют потребители по-своему (batch-декодер лоялен, подсчёт единиц — строгий).
[[nodiscard]] inline std::optional<CppStringEscape> parseCppStringEscape(std::string_view s, std::size_t pos) {
    if (pos >= s.size() || s[pos] != '\\' || pos + 1 >= s.size()) {
        return std::nullopt;
    }
    const auto hexVal = [](char c) -> int {
        if (c >= '0' && c <= '9') {
            return c - '0';
        }
        if (c >= 'a' && c <= 'f') {
            return c - 'a' + 10;
        }
        if (c >= 'A' && c <= 'F') {
            return c - 'A' + 10;
        }
        return -1;
    };
    const char e = s[pos + 1];
    std::size_t i = pos + 2;
    switch (e) {
    case '\\':
    case '\'':
    case '"':
    case '?':
        return CppStringEscape{CppStringEscape::Kind::kSimple, static_cast<uint32_t>(static_cast<unsigned char>(e)), i};
    case 'n':
        return CppStringEscape{CppStringEscape::Kind::kSimple, 0x0A, i};
    case 't':
        return CppStringEscape{CppStringEscape::Kind::kSimple, 0x09, i};
    case 'r':
        return CppStringEscape{CppStringEscape::Kind::kSimple, 0x0D, i};
    case 'a':
        return CppStringEscape{CppStringEscape::Kind::kSimple, 0x07, i};
    case 'b':
        return CppStringEscape{CppStringEscape::Kind::kSimple, 0x08, i};
    case 'f':
        return CppStringEscape{CppStringEscape::Kind::kSimple, 0x0C, i};
    case 'v':
        return CppStringEscape{CppStringEscape::Kind::kSimple, 0x0B, i};
    case 'x': {
        uint32_t v = 0;
        int n = 0;
        while (i < s.size() && n < 8) {
            const int d = hexVal(s[i]);
            if (d < 0) {
                break;
            }
            v = v * 16 + static_cast<uint32_t>(d);
            ++i;
            ++n;
        }
        if (n == 0) {
            return std::nullopt;
        }
        return CppStringEscape{CppStringEscape::Kind::kNumeric, v, i};
    }
    case 'u':
    case 'U': {
        const auto need = static_cast<std::size_t>(e == 'u' ? 4 : 8);
        if (i + need > s.size()) {
            return std::nullopt;
        }
        uint32_t v = 0;
        for (std::size_t k = 0; k < need; ++k) {
            const int d = hexVal(s[i + k]);
            if (d < 0) {
                return std::nullopt;
            }
            v = v * 16 + static_cast<uint32_t>(d);
        }
        return CppStringEscape{CppStringEscape::Kind::kCodePoint, v, i + need};
    }
    default:
        if (e >= '0' && e <= '7') {
            uint32_t v = static_cast<uint32_t>(e - '0');
            int n = 1;
            while (n < 3 && i < s.size() && s[i] >= '0' && s[i] <= '7') {
                v = v * 8 + static_cast<uint32_t>(s[i] - '0');
                ++i;
                ++n;
            }
            return CppStringEscape{CppStringEscape::Kind::kNumeric, v, i};
        }
        return std::nullopt;
    }
}

// Экранирует строку для встраивания в C++-строковый литерал: специальные символы → C++-escape.
// Управляющие (< 0x20, 0x7F) — octal фиксированной ширины (3 цифры), чтобы следующая цифра не была
// поглощена escape. Обратная операция — unescapeCppString. Единый источник кодогенерации литералов.
inline std::string escapeCppString(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (const char ch : s) {
        const unsigned char c = static_cast<unsigned char>(ch);
        switch (c) {
        case '\\':
            out += "\\\\";
            break;
        case '"':
            out += "\\\"";
            break;
        case '\n':
            out += "\\n";
            break;
        case '\t':
            out += "\\t";
            break;
        case '\r':
            out += "\\r";
            break;
        case '\0':
            out += "\\000";
            break;
        case '\a':
            out += "\\a";
            break;
        case '\b':
            out += "\\b";
            break;
        case '\f':
            out += "\\f";
            break;
        case '\v':
            out += "\\v";
            break;
        case '?':
            out += "\\?";
            break;
        default:
            if (c < 0x20 || c == 0x7F) {
                out += '\\';
                out += static_cast<char>('0' + ((c >> 6) & 0x07));
                out += static_cast<char>('0' + ((c >> 3) & 0x07));
                out += static_cast<char>('0' + (c & 0x07));
            } else {
                out += static_cast<char>(c);
            }
        }
    }
    return out;
}

// Обратная операция к escapeCppString: декодирует escape-последовательности в байты. Единый разбор
// — `parseCppStringEscape`; неизвестная escape трактуется лояльно (backslash отбрасывается) — контракт
// этой байтовой функции (round-trip с escapeCppString).
inline std::string unescapeCppString(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    std::size_t i = 0;
    while (i < s.size()) {
        if (s[i] != '\\') {
            out += s[i++];
            continue;
        }
        const std::optional<CppStringEscape> esc = parseCppStringEscape(s, i);
        if (!esc.has_value()) {
            if (i + 1 < s.size()) {
                out += s[i + 1];
                i += 2;
            } else {
                out += s[i];
                ++i;
            }
            continue;
        }
        if (esc->kind == CppStringEscape::Kind::kCodePoint) {
            appendUtf8CodePoint(out, esc->value);
        } else {
            out += static_cast<char>(esc->value);
        }
        i = esc->next;
    }
    return out;
}

} // namespace trust::utils