#pragma once

#include "utils/error.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace trust::utils {

/// Расстояние Левенштейна (вставка/удаление/замена) — ЕДИНАЯ утилита для подсказок «did you mean».
[[nodiscard]] inline std::size_t editDistance(std::string_view a, std::string_view b) {
    const std::size_t n = a.size();
    const std::size_t m = b.size();
    std::vector<std::size_t> prev(m + 1);
    std::vector<std::size_t> cur(m + 1);
    for (std::size_t j = 0; j <= m; ++j) {
        prev[j] = j;
    }
    for (std::size_t i = 1; i <= n; ++i) {
        cur[0] = i;
        for (std::size_t j = 1; j <= m; ++j) {
            const std::size_t cost = a[i - 1] == b[j - 1] ? 0 : 1;
            cur[j] = std::min({prev[j] + 1, cur[j - 1] + 1, prev[j - 1] + cost});
        }
        prev.swap(cur);
    }
    return prev[m];
}

/// Байты -> строчная hex-строка (`2 * bytes.size()` символов). Единственный кодировщик.
[[nodiscard]] inline std::string hexEncode(std::span<const std::uint8_t> bytes) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(bytes.size() * 2);
    for (const std::uint8_t b : bytes) {
        out += kHex[b >> 4];
        out += kHex[b & 0x0f];
    }
    return out;
}

/// Уже-байтовый буфер (`std::string_view`) -> hex.
[[nodiscard]] inline std::string hexEncode(std::string_view bytes) {
    return hexEncode(std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(bytes.data()), bytes.size()));
}

/// Имя файла без каталогов (после последнего '/' или '\\'); пустая строка - если путь пуст.
inline std::string_view fileNameOf(std::string_view path) noexcept {
    const std::size_t slash = path.find_last_of("/\\");
    return (slash == std::string_view::npos) ? path : path.substr(slash + 1);
}

/// Glob-сравнение: `*` - любая (возможно пустая) последовательность, `?` - ровно один
/// любой символ, остальные - литеральные. Случай-чувствительно.
constexpr bool globMatch(std::string_view pattern, std::string_view name) noexcept {
    std::size_t p = 0;
    std::size_t n = 0;
    std::size_t star = std::string_view::npos;
    std::size_t retry = 0;
    while (n < name.size()) {
        if (p < pattern.size() && (pattern[p] == '?' || pattern[p] == name[n])) {
            ++p;
            ++n;
        } else if (p < pattern.size() && pattern[p] == '*') {
            star = p++;
            retry = n;
        } else if (star != std::string_view::npos) {
            p = star + 1;
            n = ++retry;
        } else {
            return false;
        }
    }
    while (p < pattern.size() && pattern[p] == '*') {
        ++p;
    }
    return p == pattern.size();
}

/// Имя содержит namespace-квалификацию (`ns::name` / `ns::sub::name`).
/// Единый предикат: не заменять на локальный `find("::")` в потребителях.
inline bool isQualifiedName(std::string_view name) noexcept {
    return name.find("::") != std::string_view::npos;
}

/// Короткое имя квалифицированного trust-имени (часть после последнего "::").
inline std::string_view shortNameOf(std::string_view qualifiedName) noexcept {
    const std::size_t sep = qualifiedName.rfind("::");
    return sep == std::string_view::npos ? qualifiedName : qualifiedName.substr(sep + 2);
}

/// Namespace-путь квалифицированного trust-имени (часть до последнего "::").
inline std::string_view namespacePathOf(std::string_view qualifiedName) noexcept {
    const std::size_t sep = qualifiedName.rfind("::");
    return sep == std::string_view::npos ? std::string_view{} : qualifiedName.substr(0, sep);
}

/// Квалифицированное trust-имя из namespace-пути и короткого имени (пустой путь - короткое
/// имя). ЕДИНСТВЕННАЯ точка сборки trust-имени: потребители не склеивают путь и имя вручную.
/// Живёт в utils (а не в types/storage_key.hpp): имя нужно слоям ниже types (`ast`).
inline std::string qualifyTrustName(std::string_view namespacePath, std::string_view spelling) {
    if (namespacePath.empty()) {
        return std::string(spelling);
    }
    std::string result;
    result.reserve(namespacePath.size() + 2 + spelling.size());
    result.append(namespacePath);
    result.append("::");
    result.append(spelling);
    return result;
}

/// Имя namespace-алиаса без маркеров-двоеточий: `ns::`/`::ns::` -> `ns`. ЕДИНСТВЕННАЯ точка
/// нормализации записи алиаса (парсер/семантика/загрузчик не срезают `:` вручную).
inline std::string_view namespaceAliasName(std::string_view spelling) noexcept {
    while (!spelling.empty() && spelling.back() == ':') {
        spelling.remove_suffix(1);
    }
    while (!spelling.empty() && spelling.front() == ':') {
        spelling.remove_prefix(1);
    }
    return spelling;
}

/// Сокращённый путь для вывода: каталоги заменяются многоточием (`.../file.ext`).
/// Если каталогов нет - возвращает имя файла как есть.
inline std::string shortenedPath(std::string_view path) {
    const std::string_view name = fileNameOf(path);
    if (name.size() == path.size()) {
        return std::string(name);
    }
    return ".../" + std::string(name);
}

/// Префиксует КАЖДУЮ строку текста заданным префиксом (обычно `.../file:строка: `).
/// Хвостовой '\n' не создаёт лишней строки; результат всегда заканчивается '\n'.
inline std::string prefixEachLine(std::string_view text, std::string_view prefix) {
    if (!text.empty() && text.back() == '\n') {
        text.remove_suffix(1);
    }
    std::string out;
    out.reserve(text.size() + prefix.size());
    std::size_t start = 0;
    while (true) {
        const std::size_t nl = text.find('\n', start);
        const std::string_view line = text.substr(start, nl == std::string_view::npos ? std::string_view::npos : nl - start);
        out += prefix;
        out += line;
        out += '\n';
        if (nl == std::string_view::npos) {
            break;
        }
        start = nl + 1;
    }
    return out;
}

inline std::string_view trim(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r')) {
        s.remove_prefix(1);
    }
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r')) {
        s.remove_suffix(1);
    }
    return s;
}

inline bool isNumber(std::string_view s) {
    if (s.empty()) {
        return false;
    }
    size_t i = 0;
    if (s[0] == '-') {
        i = 1;
        if (i >= s.size()) {
            return false; // только минус - не число
        }
    }
    for (; i < s.size(); ++i) {
        if (!std::isdigit(static_cast<unsigned char>(s[i]))) {
            return false;
        }
    }
    return true;
}

/// Разбор целого: полное потребление строки и диапазон int. `nullopt` — не число/переполнение.
/// Единая точка декодирования целых для конфигов (синтаксис — тот же, что у `isNumber`).
[[nodiscard]] inline std::optional<int> parseInt(std::string_view s) {
    if (!isNumber(s)) {
        return std::nullopt;
    }
    int value = 0;
    const char* const begin = s.data();
    const char* const end = s.data() + s.size();
    const std::from_chars_result parsed = std::from_chars(begin, end, value);
    if (parsed.ec != std::errc() || parsed.ptr != end) {
        return std::nullopt;
    }
    return value;
}

inline std::vector<std::string_view> tokenize(std::string_view s) {
    std::vector<std::string_view> tokens;
    const char* ptr = s.data();
    size_t len = s.size();
    size_t i = 0;
    while (i < len) {
        while (i < len && (ptr[i] == ' ' || ptr[i] == '\t')) {
            ++i;
        }
        if (i >= len) {
            break;
        }
        size_t start = i;
        while (i < len && ptr[i] != ' ' && ptr[i] != '\t') {
            ++i;
        }
        tokens.push_back(std::string_view(ptr + start, i - start));
    }
    return tokens;
}

} // namespace trust::utils
