#pragma once

// JSON-экранирование строки: ЕДИНЫЙ источник для JSON-сериализаторов проекта
// (diag/serialize — диагностики, verify — сертификат `*.trustcert`). Внешние JSON-библиотеки
// не подключаются; байтовый порядок ключей — на совести вызывающего.

#include <string>
#include <string_view>

namespace trust::utils {

namespace detail {

/// Общий экранировщик JSON-строки. `script_safe` дополнительно экранирует `<` как `\u003c`,
/// чтобы встроенный в `<script>` JSON не завершил блок скрипта.
[[nodiscard]] inline std::string escapeJsonImpl(std::string_view s, bool script_safe) {
    std::string out;
    out.reserve(s.size() + 8);
    for (const unsigned char c : s) {
        switch (c) {
        case '"':
            out += "\\\"";
            break;
        case '\\':
            out += "\\\\";
            break;
        case '\n':
            out += "\\n";
            break;
        case '\r':
            out += "\\r";
            break;
        case '\t':
            out += "\\t";
            break;
        case '<':
            if (script_safe) {
                out += "\\u003c";
            } else {
                out += '<';
            }
            break;
        default:
            if (c < 0x20) {
                constexpr char kHex[] = "0123456789abcdef";
                out += "\\u00";
                out += kHex[(c >> 4) & 0xF];
                out += kHex[c & 0xF];
            } else {
                out += static_cast<char>(c);
            }
            break;
        }
    }
    return out;
}

} // namespace detail

/// Экранирует строку для вставки в JSON-значение (без обрамляющих кавычек).
[[nodiscard]] inline std::string escapeJson(std::string_view s) {
    return detail::escapeJsonImpl(s, false);
}

/// Готовый JSON string-literal (с обрамляющими кавычками), безопасный для встраивания в `<script>`.
[[nodiscard]] inline std::string jsonQuote(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 2);
    out += '"';
    out += detail::escapeJsonImpl(s, true);
    out += '"';
    return out;
}

} // namespace trust::utils
