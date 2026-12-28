#pragma once

// РАНТАЙМ-ПРИМИТИВЫ форматирования строк:
//   - `trust::formatPrintf(fmt, args...)` — printf-семантика (`snprintf`) с ПРОВЕРКОЙ ТИПОВ:
//     printf не конвертирует типы, поэтому несоответствие спецификатора и типа аргумента —
//     fail-closed исключение `std::runtime_error`; избыток аргументов допустим (как в C printf).
//   - `trust::formatDynamic(fmt, args...)` — динамическая (runtime) format-строка std::format:
//     разбор и проверка индексов/синтаксиса/типов через std::vformat (несовместимый тип/индекс —
//     `std::format_error` → `std::format_error`). Литеральная format-строка идёт статическим путём
//     (std::format) и сюда не попадает.
//
// C++ FLOOR: printf-часть — C++17; динамический std::format — C++20.

#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#include <stdexcept>

#include "trust/string_support.hpp"

#if __cplusplus >= 202002L
#include <format>
#endif

namespace trust {
namespace format_detail {

/// Типизированное runtime-значение аргумента printf (printf типы не конвертирует).
enum class PArgKind {
    SignedInt,
    UnsignedInt,
    Float,
    NarrowStr,
    WideStr,
    Pointer,
    Other,
};

struct PArgValue {
    PArgKind kind = PArgKind::Other;
    long long i = 0;
    unsigned long long u = 0;
    double f = 0.0;
    std::string narrow;
    std::wstring wide;
    const void* ptr = nullptr;
};

template <class T>
struct has_value_type {
    template <class U>
    static auto test(int) -> decltype((void)sizeof(typename U::value_type), std::true_type{});
    template <class U>
    static std::false_type test(...);
    static constexpr bool value = decltype(test<T>(0))::value;
};

template <class T>
PArgValue classifyPrintfArg(const T& value) {
    PArgValue out;
    using D = std::remove_cv_t<std::remove_reference_t<T>>;
    if constexpr (std::is_pointer_v<D>) {
        using Pointee = std::remove_cv_t<std::remove_pointer_t<D>>;
        if constexpr (std::is_same_v<Pointee, char>) {
            out.kind = PArgKind::NarrowStr;
            out.narrow = value ? std::string(value) : std::string();
        } else if constexpr (std::is_same_v<Pointee, wchar_t>) {
            out.kind = PArgKind::WideStr;
            out.wide = value ? std::wstring(value) : std::wstring();
        } else {
            out.kind = PArgKind::Pointer;
            out.ptr = static_cast<const void*>(value);
        }
    } else if constexpr (std::is_same_v<D, bool> || std::is_integral_v<D>) {
        if constexpr (std::is_same_v<D, bool> || std::is_signed_v<D>) {
            out.kind = PArgKind::SignedInt;
            out.i = static_cast<long long>(value);
            out.u = static_cast<unsigned long long>(out.i);
        } else {
            out.kind = PArgKind::UnsignedInt;
            out.u = static_cast<unsigned long long>(value);
            out.i = static_cast<long long>(out.u);
        }
    } else if constexpr (std::is_floating_point_v<D>) {
        out.kind = PArgKind::Float;
        out.f = static_cast<double>(value);
    } else if constexpr (std::is_array_v<D>) {
        using Elem = std::remove_cv_t<std::remove_extent_t<D>>;
        if constexpr (std::is_same_v<Elem, char>) {
            out.kind = PArgKind::NarrowStr;
            out.narrow = std::string(value);
        } else if constexpr (std::is_same_v<Elem, wchar_t>) {
            out.kind = PArgKind::WideStr;
            out.wide = std::wstring(value);
        }
    } else if constexpr (has_value_type<D>::value) {
        using Elem = std::remove_cv_t<std::remove_pointer_t<decltype(value.data())>>;
        if constexpr (std::is_same_v<Elem, char>) {
            out.kind = PArgKind::NarrowStr;
            out.narrow.assign(value.data(), value.size());
        } else if constexpr (std::is_same_v<Elem, wchar_t>) {
            out.kind = PArgKind::WideStr;
            out.wide.assign(value.data(), value.size());
        }
    }
    return out;
}

// Ожидаемая категория printf-аргумента — ТИПИЗИРОВАННЫЙ идентификатор (тип, не текст);
// текстовая форма — производная таблица (единственный источник для диагностики, X-macro).
#define TRUST_FORMAT_PEXPECT_TABLE(O) \
    O(Integer, "integer")             \
    O(Unsigned, "unsigned integer")   \
    O(Float, "floating point")        \
    O(Character, "character")         \
    O(String, "string")               \
    O(WideString, "wide string")      \
    O(Pointer, "pointer")             \
    O(Unknown, "value")

enum class PExpect : std::uint8_t {
#define TRUST_PEXPECT_ENUM(name, text) name,
    TRUST_FORMAT_PEXPECT_TABLE(TRUST_PEXPECT_ENUM)
#undef TRUST_PEXPECT_ENUM
        kCount,
};

inline constexpr const char* kPExpectTexts[] = {
#define TRUST_PEXPECT_TEXT(name, text) text,
    TRUST_FORMAT_PEXPECT_TABLE(TRUST_PEXPECT_TEXT)
#undef TRUST_PEXPECT_TEXT
};
static_assert(static_cast<std::size_t>(PExpect::kCount) == sizeof(kPExpectTexts) / sizeof(kPExpectTexts[0]), "PExpect text table must match the enum");

inline const char* expectText(PExpect expect) noexcept {
    return kPExpectTexts[static_cast<std::size_t>(expect)];
}

/// Единственный конвертер символ конверсии → типизированное ожидание.
inline PExpect expectOfConv(char conv) noexcept {
    switch (conv) {
    case 'd':
    case 'i':
        return PExpect::Integer;
    case 'u':
    case 'o':
    case 'x':
    case 'X':
        return PExpect::Unsigned;
    case 'f':
    case 'F':
    case 'e':
    case 'E':
    case 'g':
    case 'G':
    case 'a':
    case 'A':
        return PExpect::Float;
    case 'c':
        return PExpect::Character;
    case 's':
        return PExpect::String;
    case 'p':
        return PExpect::Pointer;
    default:
        return PExpect::Unknown;
    }
}

/// Совместимость категории значения с типизированным ожиданием (сравнение по enum, не по тексту).
inline bool kindMatchesExpect(PArgKind kind, PExpect expect) noexcept {
    switch (expect) {
    case PExpect::Integer:
    case PExpect::Unsigned:
        return kind == PArgKind::SignedInt || kind == PArgKind::UnsignedInt;
    case PExpect::Character:
        return kind == PArgKind::SignedInt || kind == PArgKind::UnsignedInt;
    case PExpect::Float:
        return kind == PArgKind::Float;
    case PExpect::String:
        return kind == PArgKind::NarrowStr;
    case PExpect::WideString:
        return kind == PArgKind::WideStr;
    case PExpect::Pointer:
        return kind == PArgKind::Pointer || kind == PArgKind::SignedInt || kind == PArgKind::UnsignedInt;
    case PExpect::Unknown:
    case PExpect::kCount:
        return false;
    }
    return false;
}

} // namespace format_detail

/// printf-совместимое форматирование с проверкой типов (fail-closed). Только узкая (char)
/// форматная строка; результат — `std::string`.
template <class... Args>
[[nodiscard]] std::string formatPrintf(const char* fmt, const Args&... args) {
    std::vector<format_detail::PArgValue> values;
    values.reserve(sizeof...(Args));
    (values.push_back(format_detail::classifyPrintfArg(args)), ...);
    if (fmt == nullptr) {
        throw std::runtime_error("formatPrintf: null format string");
    }
    const auto printF = [](const std::string& spec, const auto&... a) -> std::string {
        const int need = std::snprintf(nullptr, 0, spec.c_str(), a...);
        if (need < 0) {
            throw std::runtime_error("formatPrintf: formatting failed for conversion '" + spec + "'");
        }
        std::vector<char> buf(static_cast<std::size_t>(need) + 1);
        std::snprintf(buf.data(), buf.size(), spec.c_str(), a...);
        return std::string(buf.data(), static_cast<std::size_t>(need));
    };
    std::string out;
    std::size_t i = 0;
    std::size_t nextArg = 0;
    const std::size_t len = std::strlen(fmt);
    const auto take = [&](const char* what) -> const format_detail::PArgValue& {
        if (nextArg >= values.size()) {
            throw std::runtime_error(std::string("formatPrintf: missing argument for ") + what);
        }
        return values[nextArg++];
    };
    while (i < len) {
        if (fmt[i] != '%') {
            out += fmt[i++];
            continue;
        }
        if (i + 1 < len && fmt[i + 1] == '%') {
            out += '%';
            i += 2;
            continue;
        }
        std::string spec = "%";
        ++i;
        while (i < len && std::strchr("-+ #0", fmt[i]) != nullptr) {
            spec += fmt[i++];
        }
        if (i < len && fmt[i] == '*') {
            const format_detail::PArgValue& w = take("width");
            if (w.kind != format_detail::PArgKind::SignedInt && w.kind != format_detail::PArgKind::UnsignedInt) {
                throw std::runtime_error("formatPrintf: width '*' expects an integer argument");
            }
            spec += std::to_string(static_cast<int>(w.i));
            ++i;
        } else {
            while (i < len && std::isdigit(static_cast<unsigned char>(fmt[i]))) {
                spec += fmt[i++];
            }
        }
        if (i < len && fmt[i] == '.') {
            spec += '.';
            ++i;
            if (i < len && fmt[i] == '*') {
                const format_detail::PArgValue& p = take("precision");
                if (p.kind != format_detail::PArgKind::SignedInt && p.kind != format_detail::PArgKind::UnsignedInt) {
                    throw std::runtime_error("formatPrintf: precision '*' expects an integer argument");
                }
                if (p.i >= 0) {
                    spec += std::to_string(p.i);
                }
                ++i;
            } else {
                while (i < len && std::isdigit(static_cast<unsigned char>(fmt[i]))) {
                    spec += fmt[i++];
                }
            }
        }
        bool longString = false;
        if (i < len && (fmt[i] == 'l' || fmt[i] == 'h')) {
            const char mod = fmt[i];
            ++i;
            if (i < len && fmt[i] == mod) {
                ++i;
            }
            longString = (mod == 'l');
        } else if (i < len && (fmt[i] == 'L' || fmt[i] == 'z' || fmt[i] == 'j' || fmt[i] == 't')) {
            ++i;
        }
        if (i >= len) {
            throw std::runtime_error("formatPrintf: unterminated conversion specification");
        }
        const char conv = fmt[i++];
        if (conv == 'n') {
            throw std::runtime_error("formatPrintf: '%n' is not supported");
        }
        const format_detail::PExpect expect = (longString && conv == 's') ? format_detail::PExpect::WideString : format_detail::expectOfConv(conv);
        if (expect == format_detail::PExpect::Unknown) {
            throw std::runtime_error("formatPrintf: unknown conversion character '" + std::string(1, conv) + "'");
        }
        const format_detail::PArgValue& v = take((std::string("conversion '%") + conv + "'").c_str());
        if (!format_detail::kindMatchesExpect(v.kind, expect)) {
            throw std::runtime_error("formatPrintf: conversion '%" + std::string(1, conv) + "' expects " + format_detail::expectText(expect) +
                                     ", got incompatible argument");
        }
        if (conv == 'd' || conv == 'i') {
            out += printF(spec + "ll" + conv, v.kind == format_detail::PArgKind::SignedInt ? v.i : static_cast<long long>(v.u));
        } else if (conv == 'u' || conv == 'o' || conv == 'x' || conv == 'X') {
            out += printF(spec + "ll" + conv, v.kind == format_detail::PArgKind::UnsignedInt ? v.u : static_cast<unsigned long long>(v.i));
        } else if (conv == 'f' || conv == 'F' || conv == 'e' || conv == 'E' || conv == 'g' || conv == 'G' || conv == 'a' || conv == 'A') {
            out += printF(spec + conv, v.f);
        } else if (conv == 'c') {
            out += printF(spec + "c", static_cast<int>(v.kind == format_detail::PArgKind::SignedInt ? v.i : static_cast<long long>(v.u)));
        } else if (conv == 's') {
            if (longString) {
                std::wstring wspec(spec.begin(), spec.end());
                wspec += L"ls";
                const int need = std::swprintf(nullptr, 0, wspec.c_str(), v.wide.c_str());
                if (need < 0) {
                    throw std::runtime_error("formatPrintf: wide string formatting failed");
                }
                std::vector<wchar_t> wbuf(static_cast<std::size_t>(need) + 1);
                std::swprintf(wbuf.data(), wbuf.size(), wspec.c_str(), v.wide.c_str());
                out += trust::unicode::toNarrow(std::wstring_view(wbuf.data(), static_cast<std::size_t>(need)));
            } else {
                out += printF(spec + "s", v.narrow.c_str());
            }
        } else if (conv == 'p') {
            const void* ptr = v.kind == format_detail::PArgKind::Pointer
                                  ? v.ptr
                                  : reinterpret_cast<const void*>(static_cast<std::uintptr_t>(
                                        v.kind == format_detail::PArgKind::UnsignedInt ? v.u : static_cast<unsigned long long>(v.i)));
            out += printF(spec + "p", ptr);
        }
    }
    return out;
}

#if __cplusplus >= 202002L

/// Динамическая (runtime) format-строка std::format: разбор индексов/скобок и проверка
/// типов через std::vformat; нарушения — fail-closed `std::format_error` (C++ std-категория). Избыток аргументов
/// допустим (как в std::format). Поддерживаются `{}`, `{N}`, `{N:spec}`, `{{`, `}}`.
template <class CharT, class... Args>
[[nodiscard]] std::basic_string<CharT> formatDynamicImpl(std::basic_string_view<CharT> fmt, const Args&... args) {
    using Str = std::basic_string<CharT>;
    using Formatter = std::function<Str(const std::string&)>;
    std::vector<Formatter> formatters;
    formatters.reserve(sizeof...(Args));
    const auto addFormatter = [&](const auto& value) {
        formatters.emplace_back([&value](const std::string& spec) -> Str {
            const std::string pattern = "{:" + spec + "}";
            try {
                if constexpr (std::is_same_v<CharT, char>) {
                    return std::vformat(pattern, std::make_format_args(value));
                } else {
                    const std::wstring wpattern(pattern.begin(), pattern.end());
                    return std::vformat(wpattern, std::make_wformat_args(value));
                }
            } catch (const std::format_error& e) {
                throw std::format_error(std::string("format: incompatible format specifier: ") + e.what());
            }
        });
    };
    (addFormatter(args), ...);
    Str out;
    std::size_t i = 0;
    std::size_t autoNext = 0;
    bool usedAuto = false;
    bool usedExplicit = false;
    const CharT open = static_cast<CharT>('{');
    const CharT close = static_cast<CharT>('}');
    const CharT colonCh = static_cast<CharT>(':');
    while (i < fmt.size()) {
        const CharT c = fmt[i];
        if (c == open) {
            if (i + 1 < fmt.size() && fmt[i + 1] == open) {
                out += open;
                i += 2;
                continue;
            }
            std::size_t j = i + 1;
            while (j < fmt.size() && fmt[j] != close) {
                ++j;
            }
            if (j >= fmt.size()) {
                throw std::format_error("format: unmatched '{' in format string");
            }
            const Str inner(fmt.substr(i + 1, j - i - 1));
            const std::size_t colon = inner.find(colonCh);
            const Str argId = colon == Str::npos ? inner : inner.substr(0, colon);
            const Str spec = colon == Str::npos ? Str() : inner.substr(colon + 1);
            std::size_t idx = 0;
            if (argId.empty()) {
                usedAuto = true;
                if (usedExplicit) {
                    throw std::format_error("format: format string mixes automatic and explicit argument indices");
                }
                idx = autoNext++;
            } else {
                usedExplicit = true;
                if (usedAuto) {
                    throw std::format_error("format: format string mixes automatic and explicit argument indices");
                }
                std::size_t k = 0;
                for (const CharT ch : argId) {
                    if (ch < static_cast<CharT>('0') || ch > static_cast<CharT>('9')) {
                        throw std::format_error("format: invalid argument id in format string");
                    }
                    k = k * 10 + static_cast<std::size_t>(ch - static_cast<CharT>('0'));
                }
                idx = k;
            }
            if (idx >= formatters.size()) {
                throw std::format_error("format: format string references argument index out of range");
            }
            std::string narrowSpec;
            narrowSpec.reserve(spec.size());
            for (const CharT ch : spec) {
                narrowSpec += static_cast<char>(ch);
            }
            out += formatters[idx](narrowSpec);
            i = j + 1;
        } else if (c == close) {
            if (i + 1 < fmt.size() && fmt[i + 1] == close) {
                out += close;
                i += 2;
                continue;
            }
            throw std::format_error("format: unmatched '}' in format string");
        } else {
            out += c;
            ++i;
        }
    }
    return std::basic_string<CharT>(out);
}

template <class CharT, class... Args>
[[nodiscard]] std::basic_string<CharT> formatDynamic(const std::basic_string<CharT>& fmt, const Args&... args) {
    return formatDynamicImpl<CharT>(std::basic_string_view<CharT>(fmt.data(), fmt.size()), args...);
}

#endif // __cplusplus >= 202002L

} // namespace trust
