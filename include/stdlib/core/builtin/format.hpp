#pragma once

// Companion header of `std::format` / `std::format_error` (see `format.src`).
// The model selects the C++ representation by target standard (`@_OPTION_SWITCH_`):
//   * C++20+ : `%std::format` / `%std::format_error` (canonical std types, full C++ ABI);
//              `<format>` is pulled here.
//   * C++11..17: they do not exist; the model binds `trust::format` / `trust::FormatError`
//              (this header). Fallback supports `{}` / `{N}` replacement fields; a non-empty
//              format specifier is rejected with `FormatError` (fail-closed).
// The header is C++11-valid and safe under C++20+ as well.

#if __cplusplus >= 202002L
#include <format>
#else

#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <vector>

namespace trust {

/// C++11 fallback for `std::format_error`: formatting failure (inherits `std::runtime_error`).
class FormatError : public std::runtime_error {
  public:
    explicit FormatError(const std::string& what_arg)
    : std::runtime_error(what_arg) {}
    explicit FormatError(const char* what_arg)
    : std::runtime_error(what_arg) {}
};

namespace format_detail {

inline std::string toText(const std::string& s, int) {
    return s;
}
inline std::string toText(const char* s, int) {
    return s != nullptr ? std::string(s) : std::string("(null)");
}
inline std::string toText(bool v, int) {
    return v ? std::string("true") : std::string("false");
}
inline std::string toText(char c, int) {
    return std::string(1, c);
}
template <class T>
typename std::enable_if<std::is_arithmetic<T>::value && !std::is_same<T, bool>::value && !std::is_same<T, char>::value, std::string>::type toText(T v, int) {
    return std::to_string(v);
}
/// ADL `printData` (hidden friend of trust::Enum/Variant, generated record printer).
template <class T>
auto toText(const T& v, int) -> decltype(printData(v), std::string()) {
    return printData(v);
}
template <class T>
std::string toText(const T&, long) {
    throw FormatError("trust::format: unsupported argument type in the C++11 fallback");
}
template <class T>
std::string toText(const T& v) {
    return toText(v, 0);
}

inline void collectTexts(std::vector<std::string>&) {
}
template <class First, class... Rest>
void collectTexts(std::vector<std::string>& out, const First& first, const Rest&... rest) {
    out.push_back(toText(first));
    collectTexts(out, rest...);
}

} // namespace format_detail

/// C++11 fallback for `std::format`: replaces `{}` / `{N}` fields with argument texts.
template <class... Args>
std::string format(const std::string& fmt, const Args&... args) {
    std::vector<std::string> texts;
    texts.reserve(sizeof...(Args));
    format_detail::collectTexts(texts, args...);
    std::string out;
    out.reserve(fmt.size() + texts.size() * 8);
    std::size_t autoIndex = 0;
    for (std::size_t i = 0; i < fmt.size();) {
        const char c = fmt[i];
        if (c == '{') {
            if (i + 1 < fmt.size() && fmt[i + 1] == '{') {
                out += '{';
                i += 2;
                continue;
            }
            std::size_t j = i + 1;
            std::size_t index = 0;
            bool hasIndex = false;
            while (j < fmt.size() && fmt[j] >= '0' && fmt[j] <= '9') {
                hasIndex = true;
                index = index * 10 + static_cast<std::size_t>(fmt[j] - '0');
                ++j;
            }
            if (!hasIndex) {
                index = autoIndex;
            }
            if (j < fmt.size() && fmt[j] == ':') {
                throw FormatError("trust::format: format specifiers are not supported in the C++11 fallback");
            }
            if (j >= fmt.size() || fmt[j] != '}') {
                throw FormatError("trust::format: malformed replacement field");
            }
            if (index >= texts.size()) {
                throw FormatError("trust::format: argument index out of range");
            }
            out += texts[index];
            if (!hasIndex) {
                ++autoIndex;
            }
            i = j + 1;
        } else if (c == '}') {
            if (i + 1 < fmt.size() && fmt[i + 1] == '}') {
                out += '}';
                i += 2;
            } else {
                throw FormatError("trust::format: unmatched '}' in the format string");
            }
        } else {
            out += c;
            ++i;
        }
    }
    return out;
}

} // namespace trust

#endif