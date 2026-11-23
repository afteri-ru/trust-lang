#pragma once

#include "utils/error.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

namespace trust::utils {

// Экранирует строку для встраивания в C++-строковый литерал: все специальные символы
// превращаются в C++-escape-последовательности. Прочие управляющие (< 0x20, 0x7F) - в
// octal-escape фиксированной ширины (три цифры): иначе следующая цифра/hex-символ была бы
// поглощена escape-последовательностью и изменила бы смысл литерала.
// Обратная операция - unescapeCppString. Единый источник для кодогенерации строковых литералов.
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

// Обратная операция к escapeCppString: декодирует C++-escape-последовательности
// (backslash, quote, n, t, r, 0, a, b, f, v, ?, hex) обратно в символы.
inline std::string unescapeCppString(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        const char c = s[i];
        if (c != '\\' || i + 1 >= s.size()) {
            out += c;
            continue;
        }
        const char e = s[++i];
        switch (e) {
        case '\\':
            out += '\\';
            break;
        case '"':
            out += '"';
            break;
        case 'n':
            out += '\n';
            break;
        case 't':
            out += '\t';
            break;
        case 'r':
            out += '\r';
            break;
        case '0':
        case '1':
        case '2':
        case '3':
        case '4':
        case '5':
        case '6':
        case '7': {
            int v = e - '0';
            int n = 1;
            while (n < 3 && i + 1 < s.size() && s[i + 1] >= '0' && s[i + 1] <= '7') {
                v = v * 8 + (s[++i] - '0');
                ++n;
            }
            out += static_cast<char>(v);
            break;
        }
        case 'a':
            out += '\a';
            break;
        case 'b':
            out += '\b';
            break;
        case 'f':
            out += '\f';
            break;
        case 'v':
            out += '\v';
            break;
        case '?':
            out += '?';
            break;
        case 'x': {
            int v = 0;
            int n = 0;
            while (n < 2 && i + 1 < s.size()) {
                const char h = s[i + 1];
                int d;
                if (h >= '0' && h <= '9') {
                    d = h - '0';
                } else if (h >= 'a' && h <= 'f') {
                    d = h - 'a' + 10;
                } else if (h >= 'A' && h <= 'F') {
                    d = h - 'A' + 10;
                } else {
                    break;
                }
                v = v * 16 + d;
                ++n;
                ++i;
            }
            out += static_cast<char>(v);
            break;
        }
        default:
            out += e;
        }
    }
    return out;
}

} // namespace trust::utils
