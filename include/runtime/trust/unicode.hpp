#pragma once
// Unicode-кодеки — РАНТАЙМ-ПРИМИТИВ (не реализации trust-типов).
//
// Классы строк (`Str<Elem, Family>`) ГЕНЕРИРУЮТСЯ из stdlib/builtin/string.src;
// stdlib/builtin/string.src; их методы toWide()/toNarrow() и форматтеры зовут эти функции.
// Алгоритм живёт здесь как примитив по той же причине, что assert/format: он не выражается
// типами TrustLang (поразрядный разбор кодовых точек), а держать его EMBED-текстом в каждом
// .src значило бы дублировать.
//
// ЕДИНСТВЕННЫЙ путь конверсии — через кодовые точки (CodePoints): любая пара кодировок
// декодируется в кодовые точки и кодируется из них. Второго (прямого) разбора нет.
//
// Контракт СТРОГИЙ: невалидная последовательность (обрыв, overlong, суррогат, кодовая точка
// > U+10FFFF) — ошибка контракта std::runtime_error; никакой подмены символом U+FFFD.
// Значение, хранимое в программе, кодеком не меняется: декодирование выполняется только в
// точке явной конверсии/вывода.

#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>

namespace trust::unicode {

/// Кодовые точки Unicode (каноническое промежуточное представление всех кодеков).
using CodePoints = std::u32string;

namespace detail {

[[noreturn]] inline void fail(const char* what, std::size_t offset) {
    throw std::runtime_error(std::string("trust::unicode: ") + what + " at element " + std::to_string(offset));
}

/// Кодовая точка-скаляр: не суррогат и не выше U+10FFFF.
inline void requireScalar(char32_t cp, std::size_t offset) {
    if (cp > 0x10FFFF) {
        fail("code point out of range", offset);
    }
    if (cp >= 0xD800 && cp <= 0xDFFF) {
        fail("surrogate code point is not a scalar value", offset);
    }
}

inline CodePoints fromUtf8(const unsigned char* s, std::size_t n) {
    CodePoints out;
    out.reserve(n);
    std::size_t i = 0;
    while (i < n) {
        const unsigned char c0 = s[i];
        if (c0 < 0x80) {
            out.push_back(c0);
            ++i;
            continue;
        }
        std::size_t len = 0;
        char32_t cp = 0;
        if ((c0 & 0xE0) == 0xC0) {
            len = 2;
            cp = c0 & 0x1F;
        } else if ((c0 & 0xF0) == 0xE0) {
            len = 3;
            cp = c0 & 0x0F;
        } else if ((c0 & 0xF8) == 0xF0) {
            len = 4;
            cp = c0 & 0x07;
        } else {
            fail("invalid UTF-8 lead byte", i);
        }
        if (i + len > n) {
            fail("truncated UTF-8 sequence", i);
        }
        for (std::size_t k = 1; k < len; ++k) {
            const unsigned char c = s[i + k];
            if ((c & 0xC0) != 0x80) {
                fail("invalid UTF-8 continuation byte", i + k);
            }
            cp = static_cast<char32_t>((cp << 6) | (c & 0x3F));
        }
        if ((len == 2 && cp < 0x80) || (len == 3 && cp < 0x800) || (len == 4 && cp < 0x10000)) {
            fail("overlong UTF-8 sequence", i);
        }
        requireScalar(cp, i);
        out.push_back(cp);
        i += len;
    }
    return out;
}

inline CodePoints fromUtf16(const char16_t* s, std::size_t n) {
    CodePoints out;
    out.reserve(n);
    for (std::size_t i = 0; i < n; ++i) {
        const char16_t hi = s[i];
        if (hi >= 0xD800 && hi <= 0xDBFF) {
            if (i + 1 >= n) {
                fail("unpaired UTF-16 high surrogate", i);
            }
            const char16_t lo = s[i + 1];
            if (lo < 0xDC00 || lo > 0xDFFF) {
                fail("unpaired UTF-16 high surrogate", i);
            }
            out.push_back(static_cast<char32_t>(0x10000 + ((static_cast<char32_t>(hi) - 0xD800) << 10) + (static_cast<char32_t>(lo) - 0xDC00)));
            ++i;
        } else if (hi >= 0xDC00 && hi <= 0xDFFF) {
            fail("unpaired UTF-16 low surrogate", i);
        } else {
            out.push_back(hi);
        }
    }
    return out;
}

inline CodePoints fromUtf32(const char32_t* s, std::size_t n) {
    CodePoints out;
    out.reserve(n);
    for (std::size_t i = 0; i < n; ++i) {
        requireScalar(s[i], i);
        out.push_back(s[i]);
    }
    return out;
}

inline std::u8string encodeUtf8(const CodePoints& cps) {
    std::u8string out;
    out.reserve(cps.size());
    for (std::size_t i = 0; i < cps.size(); ++i) {
        const char32_t cp = cps[i];
        requireScalar(cp, i);
        if (cp < 0x80) {
            out.push_back(static_cast<char8_t>(cp));
        } else if (cp < 0x800) {
            out.push_back(static_cast<char8_t>(0xC0 | (cp >> 6)));
            out.push_back(static_cast<char8_t>(0x80 | (cp & 0x3F)));
        } else if (cp < 0x10000) {
            out.push_back(static_cast<char8_t>(0xE0 | (cp >> 12)));
            out.push_back(static_cast<char8_t>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char8_t>(0x80 | (cp & 0x3F)));
        } else {
            out.push_back(static_cast<char8_t>(0xF0 | (cp >> 18)));
            out.push_back(static_cast<char8_t>(0x80 | ((cp >> 12) & 0x3F)));
            out.push_back(static_cast<char8_t>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char8_t>(0x80 | (cp & 0x3F)));
        }
    }
    return out;
}

inline std::u16string encodeUtf16(const CodePoints& cps) {
    std::u16string out;
    out.reserve(cps.size());
    for (std::size_t i = 0; i < cps.size(); ++i) {
        const char32_t cp = cps[i];
        requireScalar(cp, i);
        if (cp < 0x10000) {
            out.push_back(static_cast<char16_t>(cp));
        } else {
            const char32_t v = cp - 0x10000;
            out.push_back(static_cast<char16_t>(0xD800 + (v >> 10)));
            out.push_back(static_cast<char16_t>(0xDC00 + (v & 0x3FF)));
        }
    }
    return out;
}

inline std::u32string encodeUtf32(const CodePoints& cps) {
    for (std::size_t i = 0; i < cps.size(); ++i) {
        requireScalar(cps[i], i);
    }
    return cps;
}

inline std::wstring encodeWide(const CodePoints& cps) {
    if constexpr (sizeof(wchar_t) == 2) {
        const std::u16string u = encodeUtf16(cps);
        return std::wstring(u.begin(), u.end());
    } else {
        static_assert(sizeof(wchar_t) == sizeof(char32_t) && "wchar_t must be 16 or 32 bits");
        std::wstring out;
        out.reserve(cps.size());
        for (std::size_t i = 0; i < cps.size(); ++i) {
            requireScalar(cps[i], i);
            out.push_back(static_cast<wchar_t>(cps[i]));
        }
        return out;
    }
}

inline std::string charsOf(const std::u8string& s) {
    return std::string(reinterpret_cast<const char*>(s.data()), s.size());
}

} // namespace detail

// --- Декодирование в кодовые точки (строгое) ---

template <class CharT>
[[nodiscard]] inline CodePoints decode(std::basic_string_view<CharT> s) {
    if constexpr (std::is_same_v<CharT, char> || std::is_same_v<CharT, char8_t>) {
        return detail::fromUtf8(reinterpret_cast<const unsigned char*>(s.data()), s.size());
    } else if constexpr (std::is_same_v<CharT, char16_t>) {
        return detail::fromUtf16(s.data(), s.size());
    } else if constexpr (std::is_same_v<CharT, char32_t>) {
        return detail::fromUtf32(s.data(), s.size());
    } else if constexpr (std::is_same_v<CharT, wchar_t>) {
        if constexpr (sizeof(wchar_t) == 2) {
            std::u16string units;
            units.reserve(s.size());
            for (const wchar_t wc : s) {
                units.push_back(static_cast<char16_t>(wc));
            }
            return detail::fromUtf16(units.data(), units.size());
        } else {
            static_assert(sizeof(wchar_t) == sizeof(char32_t) && "wchar_t must be 16 or 32 bits");
            std::u32string units;
            units.reserve(s.size());
            for (const wchar_t wc : s) {
                units.push_back(static_cast<char32_t>(wc));
            }
            return detail::fromUtf32(units.data(), units.size());
        }
    } else {
        static_assert(std::is_same_v<CharT, void> && "trust string element must be char/char8_t/char16_t/char32_t/wchar_t");
    }
}

template <class CharT>
[[nodiscard]] inline CodePoints decode(const std::basic_string<CharT>& s) {
    return decode(std::basic_string_view<CharT>(s));
}

template <class CharT>
[[nodiscard]] inline CodePoints decode(const CharT* s) {
    return decode(std::basic_string_view<CharT>(s));
}

// --- Кодирование из кодовых точек (строгое) ---

[[nodiscard]] inline std::u8string encodeUtf8(const CodePoints& cps) {
    return detail::encodeUtf8(cps);
}
[[nodiscard]] inline std::u16string encodeUtf16(const CodePoints& cps) {
    return detail::encodeUtf16(cps);
}
[[nodiscard]] inline std::u32string encodeUtf32(const CodePoints& cps) {
    return detail::encodeUtf32(cps);
}
[[nodiscard]] inline std::wstring encodeWide(const CodePoints& cps) {
    return detail::encodeWide(cps);
}

// --- Конверсии, вызываемые методами toWide()/toNarrow() генерируемых строк ---
// Единственный путь: decode → encode. Имя функции — по целевому семейству.

template <class CharT>
[[nodiscard]] inline std::string toNarrow(std::basic_string_view<CharT> s) {
    if constexpr (std::is_same_v<CharT, char>) {
        return std::string(s); // своё семейство — копия без перекодировки (контракт self-conversion)
    } else {
        return detail::charsOf(detail::encodeUtf8(decode(s)));
    }
}

template <class CharT>
[[nodiscard]] inline std::wstring toWide(std::basic_string_view<CharT> s) {
    if constexpr (std::is_same_v<CharT, wchar_t>) {
        return std::wstring(s);
    } else {
        return detail::encodeWide(decode(s));
    }
}

template <class CharT>
[[nodiscard]] inline std::string toNarrow(const std::basic_string<CharT>& s) {
    return toNarrow(std::basic_string_view<CharT>(s));
}

template <class CharT>
[[nodiscard]] inline std::wstring toWide(const std::basic_string<CharT>& s) {
    return toWide(std::basic_string_view<CharT>(s));
}

template <class CharT>
[[nodiscard]] inline std::u8string toUtf8(std::basic_string_view<CharT> s) {
    if constexpr (std::is_same_v<CharT, char8_t>) {
        return std::u8string(s);
    } else {
        return detail::encodeUtf8(decode(s));
    }
}

template <class CharT>
[[nodiscard]] inline std::u16string toUtf16(std::basic_string_view<CharT> s) {
    if constexpr (std::is_same_v<CharT, char16_t>) {
        return std::u16string(s);
    } else {
        return detail::encodeUtf16(decode(s));
    }
}

template <class CharT>
[[nodiscard]] inline std::u32string toUtf32(std::basic_string_view<CharT> s) {
    if constexpr (std::is_same_v<CharT, char32_t>) {
        return std::u32string(s);
    } else {
        return detail::encodeUtf32(decode(s));
    }
}

} // namespace trust::unicode