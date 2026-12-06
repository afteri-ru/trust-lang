#pragma once
// Unicode-кодеки — РАНТАЙМ-ПРИМИТИВ (не реализации trust-типов).
//
// Классы строк (`Str<Elem, Alloc>`) ГЕНЕРИРУЮТСЯ из stdlib/builtin/string.src;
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
#include <type_traits>
#if __cplusplus >= 201703L
#include <string_view>
#endif

namespace trust {
namespace unicode {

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

// UTF-8-байты (std::string) — доступны под любым стандартом; не зависят от char8_t.
inline std::string encodeUtf8Bytes(const CodePoints& cps) {
    std::string out;
    out.reserve(cps.size());
    for (std::size_t i = 0; i < cps.size(); ++i) {
        const char32_t cp = cps[i];
        requireScalar(cp, i);
        if (cp < 0x80) {
            out.push_back(static_cast<char>(cp));
        } else if (cp < 0x800) {
            out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else if (cp < 0x10000) {
            out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else {
            out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
    }
    return out;
}

#if defined(__cpp_char8_t)
inline std::u8string encodeUtf8(const CodePoints& cps) {
    const std::string bytes = encodeUtf8Bytes(cps);
    return std::u8string(reinterpret_cast<const char8_t*>(bytes.data()), bytes.size());
}
#endif // __cpp_char8_t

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

#if defined(__cpp_char8_t)
inline std::string charsOf(const std::u8string& s) {
    return std::string(reinterpret_cast<const char*>(s.data()), s.size());
}
#endif // __cpp_char8_t

} // namespace detail

// --- Декодирование в кодовые точки (строгое) ---
// БАЗА (C++11): вход — (ptr,len); диспетчеризация по типу элемента — перегрузкой (без `if constexpr`).
// Обёртки `std::basic_string`/C-строка и (под C++17) `std::basic_string_view` — форвардеры на базу.

[[nodiscard]] inline CodePoints decode(const char* s, std::size_t n) {
    return detail::fromUtf8(reinterpret_cast<const unsigned char*>(s), n);
}
#if defined(__cpp_char8_t)
[[nodiscard]] inline CodePoints decode(const char8_t* s, std::size_t n) {
    return detail::fromUtf8(reinterpret_cast<const unsigned char*>(s), n);
}
#endif
[[nodiscard]] inline CodePoints decode(const char16_t* s, std::size_t n) {
    return detail::fromUtf16(s, n);
}
[[nodiscard]] inline CodePoints decode(const char32_t* s, std::size_t n) {
    return detail::fromUtf32(s, n);
}
[[nodiscard]] inline CodePoints decode(const wchar_t* s, std::size_t n) {
    if (sizeof(wchar_t) == 2) {
        std::u16string units;
        units.reserve(n);
        for (std::size_t i = 0; i < n; ++i) {
            units.push_back(static_cast<char16_t>(s[i]));
        }
        return detail::fromUtf16(units.data(), units.size());
    }
    static_assert(sizeof(wchar_t) == sizeof(char32_t) && "wchar_t must be 16 or 32 bits");
    std::u32string units;
    units.reserve(n);
    for (std::size_t i = 0; i < n; ++i) {
        units.push_back(static_cast<char32_t>(s[i]));
    }
    return detail::fromUtf32(units.data(), units.size());
}

template <class CharT>
[[nodiscard]] inline CodePoints decode(const std::basic_string<CharT>& s) {
    return decode(s.data(), s.size());
}

template <class CharT>
[[nodiscard]] inline CodePoints decode(const CharT* s) {
    return decode(s, std::char_traits<CharT>::length(s));
}

// --- Кодирование из кодовых точек (строгое) ---

#if defined(__cpp_char8_t)
[[nodiscard]] inline std::u8string encodeUtf8(const CodePoints& cps) {
    return detail::encodeUtf8(cps);
}
#endif // __cpp_char8_t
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
// Собственное семейство — копия без перекодировки (контракт self-conversion): отдельная перегрузка базы.

[[nodiscard]] inline std::string toNarrow(const char* s, std::size_t n) {
    return std::string(s, n);
}
#if defined(__cpp_char8_t)
[[nodiscard]] inline std::string toNarrow(const char8_t* s, std::size_t n) {
    return detail::encodeUtf8Bytes(decode(s, n));
}
#endif
[[nodiscard]] inline std::string toNarrow(const char16_t* s, std::size_t n) {
    return detail::encodeUtf8Bytes(decode(s, n));
}
[[nodiscard]] inline std::string toNarrow(const char32_t* s, std::size_t n) {
    return detail::encodeUtf8Bytes(decode(s, n));
}
[[nodiscard]] inline std::string toNarrow(const wchar_t* s, std::size_t n) {
    return detail::encodeUtf8Bytes(decode(s, n));
}

[[nodiscard]] inline std::wstring toWide(const wchar_t* s, std::size_t n) {
    return std::wstring(s, n);
}
[[nodiscard]] inline std::wstring toWide(const char* s, std::size_t n) {
    return detail::encodeWide(decode(s, n));
}
#if defined(__cpp_char8_t)
[[nodiscard]] inline std::wstring toWide(const char8_t* s, std::size_t n) {
    return detail::encodeWide(decode(s, n));
}
#endif
[[nodiscard]] inline std::wstring toWide(const char16_t* s, std::size_t n) {
    return detail::encodeWide(decode(s, n));
}
[[nodiscard]] inline std::wstring toWide(const char32_t* s, std::size_t n) {
    return detail::encodeWide(decode(s, n));
}

#if defined(__cpp_char8_t)
[[nodiscard]] inline std::u8string toUtf8(const char8_t* s, std::size_t n) {
    return std::u8string(s, n);
}
[[nodiscard]] inline std::u8string toUtf8(const char* s, std::size_t n) {
    return detail::encodeUtf8(decode(s, n));
}
[[nodiscard]] inline std::u8string toUtf8(const char16_t* s, std::size_t n) {
    return detail::encodeUtf8(decode(s, n));
}
[[nodiscard]] inline std::u8string toUtf8(const char32_t* s, std::size_t n) {
    return detail::encodeUtf8(decode(s, n));
}
[[nodiscard]] inline std::u8string toUtf8(const wchar_t* s, std::size_t n) {
    return detail::encodeUtf8(decode(s, n));
}
#endif // __cpp_char8_t

[[nodiscard]] inline std::u16string toUtf16(const char16_t* s, std::size_t n) {
    return std::u16string(s, n);
}
[[nodiscard]] inline std::u16string toUtf16(const char* s, std::size_t n) {
    return detail::encodeUtf16(decode(s, n));
}
#if defined(__cpp_char8_t)
[[nodiscard]] inline std::u16string toUtf16(const char8_t* s, std::size_t n) {
    return detail::encodeUtf16(decode(s, n));
}
#endif
[[nodiscard]] inline std::u16string toUtf16(const char32_t* s, std::size_t n) {
    return detail::encodeUtf16(decode(s, n));
}
[[nodiscard]] inline std::u16string toUtf16(const wchar_t* s, std::size_t n) {
    return detail::encodeUtf16(decode(s, n));
}

[[nodiscard]] inline std::u32string toUtf32(const char32_t* s, std::size_t n) {
    return std::u32string(s, n);
}
[[nodiscard]] inline std::u32string toUtf32(const char* s, std::size_t n) {
    return detail::encodeUtf32(decode(s, n));
}
#if defined(__cpp_char8_t)
[[nodiscard]] inline std::u32string toUtf32(const char8_t* s, std::size_t n) {
    return detail::encodeUtf32(decode(s, n));
}
#endif
[[nodiscard]] inline std::u32string toUtf32(const char16_t* s, std::size_t n) {
    return detail::encodeUtf32(decode(s, n));
}
[[nodiscard]] inline std::u32string toUtf32(const wchar_t* s, std::size_t n) {
    return detail::encodeUtf32(decode(s, n));
}

// --- Обёртки на std::basic_string (C++11) ---
template <class CharT>
[[nodiscard]] inline std::string toNarrow(const std::basic_string<CharT>& s) {
    return toNarrow(s.data(), s.size());
}
template <class CharT>
[[nodiscard]] inline std::wstring toWide(const std::basic_string<CharT>& s) {
    return toWide(s.data(), s.size());
}

// --- Обёртки на std::basic_string_view (C++17+): форвардеры на базу ---
#if __cplusplus >= 201703L
template <class CharT>
[[nodiscard]] inline CodePoints decode(std::basic_string_view<CharT> s) {
    return decode(s.data(), s.size());
}
template <class CharT>
[[nodiscard]] inline std::string toNarrow(std::basic_string_view<CharT> s) {
    return toNarrow(s.data(), s.size());
}
template <class CharT>
[[nodiscard]] inline std::wstring toWide(std::basic_string_view<CharT> s) {
    return toWide(s.data(), s.size());
}
#if defined(__cpp_char8_t)
template <class CharT>
[[nodiscard]] inline std::u8string toUtf8(std::basic_string_view<CharT> s) {
    return toUtf8(s.data(), s.size());
}
#endif
template <class CharT>
[[nodiscard]] inline std::u16string toUtf16(std::basic_string_view<CharT> s) {
    return toUtf16(s.data(), s.size());
}
template <class CharT>
[[nodiscard]] inline std::u32string toUtf32(std::basic_string_view<CharT> s) {
    return toUtf32(s.data(), s.size());
}
#endif // __cplusplus >= 201703L

} // namespace unicode
} // namespace trust