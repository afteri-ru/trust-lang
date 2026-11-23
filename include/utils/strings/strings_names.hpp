// ЕДИНЫЙ ОБРАТИМЫЙ кодек trust-имени в C++-идентификатор (R5). Три формы:
//   * безопасное ASCII-имя (`[A-Za-z_][A-Za-z0-9_]*`, не C++-ключевое слово, не начинается с
//     `u_`/`ru_`) отображается тождественно;
//   * ПОЛНОСТЬЮ русскоязычное имя (только кириллица, цифры и `_`) -> `ru_` + обратимая
//     транслитерация (расширенный читаемый ГОСТ, таблица ниже);
//   * любое иное небезопасное имя (смешанные кодировки, не-русский Unicode, ключевое слово,
//     похожее на маркер) -> `u_` + непрерывные hex-пары (имя с этим префиксом ПОЛНОСТЬЮ состоит
//     из парных hex-символов, без разделителей).
// Схема инъективна: `decodeIdent(encodeIdent(x)) == x`.
// Маркеры обязаны быть стандартными C++-идентификаторами: `$` нестандартен (clang отвергает его
// при -pedantic).
#pragma once

#include "utils/error.hpp"
#include "utils/strings/strings_text.hpp"
#include "utils/strings/strings_utf8.hpp"

#include <cctype>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

namespace trust::utils {

namespace detail {

/// Значение hex-разряда (верхний/нижний регистр) или -1 для недопустимого символа.
[[nodiscard]] inline int hexDigitValue(char c) noexcept {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    return -1;
}

/// Буква русского алфавита (А-Я/а-я, Ё/ё). Иные кириллические буквы (украинские и т.п.) — не русские.
[[nodiscard]] inline bool isRussianLetter(char32_t cp) noexcept {
    return (cp >= 0x410 && cp <= 0x44F) || cp == 0x401 || cp == 0x451;
}

/// Запись транслитерации: русская буква (строчная и прописная) и её латинский код (строчный).
struct RuLetter {
    char32_t lower;
    char32_t upper;
    std::string_view code;
};

[[nodiscard]] inline bool isAsciiUpper(char c) noexcept {
    return c >= 'A' && c <= 'Z';
}

/// Расширенный читаемый ГОСТ: `y` зарезервирован как введениe digraph (`yo/yu/ya` — ё/ю/я),
/// поэтому для освободившихся букв добавлены `yw/ye/yq/yy`; `х`->`x` и `щ`->`shh` устраняют
/// неоднозначность диграфов. Набор кодов уникально декодируем (ни один код не разлагается в
/// последовательность других), поэтому `decodeIdent(encodeIdent(x)) == x` (проверка — unit-тест).
inline constexpr RuLetter kRuLetters[] = {
    {0x430, 0x410, "a"},   // а
    {0x431, 0x411, "b"},   // б
    {0x432, 0x412, "v"},   // в
    {0x433, 0x413, "g"},   // г
    {0x434, 0x414, "d"},   // д
    {0x435, 0x415, "e"},   // е
    {0x436, 0x416, "zh"},  // ж
    {0x437, 0x417, "z"},   // з
    {0x438, 0x418, "i"},   // и
    {0x439, 0x419, "j"},   // й
    {0x43A, 0x41A, "k"},   // к
    {0x43B, 0x41B, "l"},   // л
    {0x43C, 0x41C, "m"},   // м
    {0x43D, 0x41D, "n"},   // н
    {0x43E, 0x41E, "o"},   // о
    {0x43F, 0x41F, "p"},   // п
    {0x440, 0x420, "r"},   // р
    {0x441, 0x421, "s"},   // с
    {0x442, 0x422, "t"},   // т
    {0x443, 0x423, "u"},   // у
    {0x444, 0x424, "f"},   // ф
    {0x445, 0x425, "x"},   // х
    {0x446, 0x426, "c"},   // ц
    {0x447, 0x427, "ch"},  // ч
    {0x448, 0x428, "sh"},  // ш
    {0x449, 0x429, "shh"}, // щ
    {0x44A, 0x42A, "yy"},  // ъ
    {0x44B, 0x42B, "yw"},  // ы
    {0x44C, 0x42C, "yq"},  // ь
    {0x44D, 0x42D, "ye"},  // э
    {0x44E, 0x42E, "yu"},  // ю
    {0x44F, 0x42F, "ya"},  // я
    {0x451, 0x401, "yo"},  // ё
};

/// Находит букву по ru-коду ЕДИНОГО регистра (код прописной буквы — прописной); nullptr — код неизвестен.
[[nodiscard]] inline const RuLetter* findRuLetter(std::string_view code) noexcept {
    if (code.empty()) {
        return nullptr;
    }
    const bool upper = isAsciiUpper(code.front());
    for (const RuLetter& letter : kRuLetters) {
        if (letter.code.size() != code.size()) {
            continue;
        }
        bool match = true;
        for (std::size_t i = 0; i < code.size(); ++i) {
            const char expected = upper ? static_cast<char>(std::toupper(static_cast<unsigned char>(letter.code[i]))) : letter.code[i];
            if (code[i] != expected) {
                match = false;
                break;
            }
        }
        if (match) {
            return &letter;
        }
    }
    return nullptr;
}

/// Находит запись транслитерации по русской букве (строчной или прописной).
[[nodiscard]] inline const RuLetter* findRuLetterByCp(char32_t cp) noexcept {
    for (const RuLetter& letter : kRuLetters) {
        if (cp == letter.lower || cp == letter.upper) {
            return &letter;
        }
    }
    return nullptr;
}

/// Выводит кириллическую букву (U+0400..U+04FF — всегда 2 байта UTF-8). Направление ВЫВОДА:
/// разбор UTF-8 остаётся единственным кодеком `strings_utf8.hpp` (второго разбора здесь нет).
inline void appendCyrillicLetter(std::string& out, char32_t cp) {
    out += static_cast<char>(0xC0 | (cp >> 6));
    out += static_cast<char>(0x80 | (cp & 0x3F));
}

/// Строка — ПОЛНОСТЬЮ русскоязычный идентификатор: только кириллица, цифры и `_`, минимум одна
/// кириллическая буква. Смешанные (ASCII-буква + не-ASCII) сюда НЕ попадают -> `u_`-схема.
[[nodiscard]] inline bool isFullyRussianIdent(std::string_view name) noexcept {
    const char* p = name.data();
    const char* end = p + name.size();
    bool hasLetter = false;
    while (p < end) {
        const std::optional<char32_t> cp = decodeUtf8CodePoint(p, end);
        if (!cp.has_value()) {
            return false;
        }
        if (isRussianLetter(*cp)) {
            hasLetter = true;
            continue;
        }
        if (*cp < 0x80) {
            const char ch = static_cast<char>(*cp);
            if (ch == '_' || (ch >= '0' && ch <= '9')) {
                continue;
            }
        }
        return false;
    }
    return hasLetter;
}

/// Русское имя -> транслитерация (без `ru_`-префикса). Цифры/`_` копируются дословно.
[[nodiscard]] inline std::string encodeRuPayload(std::string_view name) {
    std::string out;
    out.reserve(name.size());
    const char* p = name.data();
    const char* end = p + name.size();
    while (p < end) {
        const std::optional<char32_t> cp = decodeUtf8CodePoint(p, end);
        EXPECT(cp.has_value() && "encodeIdent: invalid UTF-8 sequence in a Russian identifier");
        const char32_t c = *cp;
        if (c < 0x80) {
            out += static_cast<char>(c);
            continue;
        }
        const RuLetter* letter = findRuLetterByCp(c);
        EXPECT(letter != nullptr && "encodeIdent: non-Russian letter in a fully-Russian identifier");
        const bool upper = (c == letter->upper);
        for (const char code : letter->code) {
            out += upper ? static_cast<char>(std::toupper(static_cast<unsigned char>(code))) : code;
        }
    }
    return out;
}

/// Транслитерация -> русское имя (UTF-8). ЕДИНСТВЕННАЯ точка разбора `ru_`-схемы.
[[nodiscard]] inline std::string decodeRuPayload(std::string_view payload) {
    std::string out;
    out.reserve(payload.size());
    std::size_t i = 0;
    while (i < payload.size()) {
        const char c = payload[i];
        if (c == '_' || (c >= '0' && c <= '9')) {
            out += c;
            ++i;
            continue;
        }
        std::size_t len = 1;
        if (i + 2 < payload.size() && (payload.compare(i, 3, "shh") == 0 || payload.compare(i, 3, "SHH") == 0)) {
            len = 3; // щ: 'sh' — её префикс, поэтому трёхсимвольное совпадение проверяется первым
        } else if (i + 1 < payload.size() && findRuLetter(payload.substr(i, 2)) != nullptr) {
            len = 2;
        }
        EXPECT(i + len <= payload.size() && "decodeIdent: truncated ru_ transliteration code");
        const std::string_view code = payload.substr(i, len);
        const RuLetter* letter = findRuLetter(code);
        EXPECT(letter != nullptr && "decodeIdent: unknown ru_ transliteration code");
        appendCyrillicLetter(out, isAsciiUpper(code.front()) ? letter->upper : letter->lower);
        i += len;
    }
    return out;
}

} // namespace detail

/// Префикс идентификатора для небезопасного НЕ-русского имени: `u_` + непрерывные hex-пары
/// (имя с этим префиксом ПОЛНОСТЬЮ состоит из парных hex-символов, без разделителей).
inline constexpr std::string_view kUtfIdentMarker = "u_";

/// Префикс идентификатора для полностью русскоязычного имени: `ru_` + обратимая транслитерация.
inline constexpr std::string_view kRuIdentMarker = "ru_";

/// Ключевые слова C++ (включая контекстные final/override/import/module), конфликтующие с
/// идентификаторами: такое trust-имя обязано экранироваться, иначе генерируемый C++ не скомпилируется.
[[nodiscard]] inline bool isCppKeywordIdent(std::string_view s) noexcept {
    static constexpr std::string_view kKeywords[] = {
        "alignas",  "alignof",  "and",       "and_eq",       "asm",       "auto",       "bitand",        "bitor",       "bool",
        "break",    "case",     "catch",     "char",         "char8_t",   "char16_t",   "char32_t",      "class",       "compl",
        "concept",  "const",    "consteval", "constexpr",    "constinit", "const_cast", "continue",      "co_await",    "co_return",
        "co_yield", "decltype", "default",   "delete",       "do",        "double",     "dynamic_cast",  "else",        "enum",
        "explicit", "export",   "extern",    "false",        "float",     "for",        "friend",        "goto",        "if",
        "inline",   "int",      "long",      "mutable",      "namespace", "new",        "noexcept",      "not",         "not_eq",
        "nullptr",  "operator", "or",        "or_eq",        "private",   "protected",  "public",        "register",    "reinterpret_cast",
        "requires", "return",   "short",     "signed",       "sizeof",    "static",     "static_assert", "static_cast", "struct",
        "switch",   "template", "this",      "thread_local", "throw",     "true",       "try",           "typedef",     "typeid",
        "typename", "union",    "unsigned",  "using",        "virtual",   "void",       "volatile",      "wchar_t",     "while",
        "xor",      "xor_eq",   "final",     "override",     "import",    "module",
    };
    for (const std::string_view kw : kKeywords) {
        if (s == kw) {
            return true;
        }
    }
    return false;
}

/// Имя является "плоским" C++-идентификатором без экранирования.
[[nodiscard]] inline bool isPlainCppIdent(std::string_view s) noexcept {
    if (s.empty()) {
        return false;
    }
    const auto first = static_cast<unsigned char>(s.front());
    if (!(std::isalpha(first) || first == '_')) {
        return false;
    }
    for (const char c : s) {
        const auto b = static_cast<unsigned char>(c);
        if (!(std::isalnum(b) || b == '_')) {
            return false;
        }
    }
    return true;
}

/// Требуется ли экранирование сегмента (небезопасное имя / ключевое слово / похоже на маркер).
[[nodiscard]] inline bool needsIdentEscape(std::string_view s) noexcept {
    return !isPlainCppIdent(s) || s.starts_with(kUtfIdentMarker) || s.starts_with(kRuIdentMarker) || isCppKeywordIdent(s);
}

/// Закодировать ОДИН сегмент trust-имени (UTF-8, без `::`) в C++-идентификатор. Обратимо.
[[nodiscard]] inline std::string encodeIdent(std::string_view name) {
    if (name.empty()) {
        return {};
    }
    if (!needsIdentEscape(name)) {
        return std::string(name);
    }
    if (detail::isFullyRussianIdent(name)) {
        std::string out(kRuIdentMarker);
        out += detail::encodeRuPayload(name);
        return out;
    }
    return std::string(kUtfIdentMarker) + hexEncode(name);
}

/// Обратное преобразование: C++-идентификатор -> trust-имя (UTF-8). ЕДИНСТВЕННАЯ точка декода.
[[nodiscard]] inline std::string decodeIdent(std::string_view ident) {
    if (ident.starts_with(kUtfIdentMarker)) {
        const std::string_view payload = ident.substr(kUtfIdentMarker.size());
        EXPECT(payload.size() % 2 == 0 && "decodeIdent: u_ payload must be an even-length hex string");
        std::string out;
        out.reserve(payload.size() / 2);
        for (std::size_t i = 0; i < payload.size(); i += 2) {
            const int hi = detail::hexDigitValue(payload[i]);
            const int lo = detail::hexDigitValue(payload[i + 1]);
            EXPECT(hi >= 0 && lo >= 0 && "decodeIdent: non-hex digit in u_ payload");
            out += static_cast<char>((hi << 4) | lo);
        }
        return out;
    }
    if (ident.starts_with(kRuIdentMarker)) {
        return detail::decodeRuPayload(ident.substr(kRuIdentMarker.size()));
    }
    return std::string(ident);
}

/// trust-имя (возможно квалифицированное `ns::f`/`::f`, локальное `$x`) -> C++-имя.
/// Ведущий `$` срезается (локальная переменная), `::` разбирается по сегментам.
[[nodiscard]] inline std::string nameToCpp(std::string_view name);

/// C++-путь namespace-контейнера: каждый сегмент через `encodeIdent` (`ns::sub` -> `ns::sub`).
/// ЕДИНАЯ точка маппинга сегментов (кодоген типов и идентификаторов).
[[nodiscard]] inline std::string cppNamespacePath(std::string_view ns) {
    std::string result;
    std::size_t pos = 0;
    while (pos <= ns.size()) {
        const std::size_t sep = ns.find("::", pos);
        const std::string_view seg = (sep == std::string_view::npos) ? ns.substr(pos) : ns.substr(pos, sep - pos);
        if (!seg.empty()) {
            if (!result.empty()) {
                result += "::";
            }
            result += encodeIdent(seg);
        }
        if (sep == std::string_view::npos) {
            break;
        }
        pos = sep + 2;
    }
    return result;
}

/// Единый C++-идентификатор для ОДНОГО сегмента имени (без `::`). Кодоген обязан манглить
/// квалифицированные имена через `qualifiedCppName`, а не передавать их в `nameToCpp`
/// (иначе сегмент с `::` был бы экранирован целиком). Ведущий `$`-сигил локальной переменной
/// срезается (локальная `$x` → `x`, согласовано с embed-ссылками `{% $x %}`); спец-имя `$$`
/// (родитель) не трогаем.
[[nodiscard]] inline std::string cppIdent(std::string_view segment) {
    EXPECT(segment.find("::") == std::string_view::npos && "cppIdent expects a single name segment (no '::')");
    if (!segment.empty() && segment.front() == '$' && segment.size() > 1 && segment[1] != '$') {
        segment.remove_prefix(1);
    }
    return encodeIdent(segment);
}

/// C++-имя trust-сущности по её (возможно квалифицированному) trust-имени:
/// `ns::f` -> `ns::f`, `ns::Class::f` -> `ns::Class::f`, `::f` -> `f`.
[[nodiscard]] inline std::string qualifiedCppName(std::string_view trustName) {
    std::string_view qualified = trustName;
    if (qualified.rfind("::", 0) == 0) {
        qualified.remove_prefix(2); // глобальная область `::f`
    }
    const std::size_t sep = qualified.rfind("::");
    if (sep == std::string_view::npos) {
        return cppIdent(qualified);
    }
    return cppNamespacePath(qualified.substr(0, sep)) + "::" + cppIdent(qualified.substr(sep + 2));
}

/// C++-имя в DECLARATION-позиции: объявление всегда лежит в своей лексической области
/// (namespace/структура), поэтому эмитится КОРОТКОЕ имя (`ns::Class::field` -> `field`).
[[nodiscard]] inline std::string cppDeclName(std::string_view trustName) {
    const std::size_t sep = trustName.rfind("::");
    const std::string_view shortName = (sep == std::string_view::npos) ? trustName : trustName.substr(sep + 2);
    return cppIdent(shortName);
}

[[nodiscard]] inline std::string nameToCpp(std::string_view name) {
    if (!name.empty() && name.front() == '$' && name.size() > 1 && name[1] != '$') {
        name.remove_prefix(1);
    }
    if (name.find("::") != std::string_view::npos) {
        return qualifiedCppName(name);
    }
    return encodeIdent(name);
}

} // namespace trust::utils
