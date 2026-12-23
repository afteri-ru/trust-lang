#pragma once

// Конфигурация проекта `.trust-format` — ЕДИНЫЙ владелец разбора файла.
// Файл читают: компиляторный конвейер (эффективный список keywords) и инструмент форматирования
// (настройки раскладки). Аналог Cargo/clang-format: проектную конфигурацию читает драйвер,
// ядро получает уже разрешённые ДАННЫЕ ([pipeline.declarative]/[backend.no-reanalysis]); второго парсера файла быть не должно ([fact.owner]).

#include <string>
#include <string_view>
#include <vector>

namespace trust::config {

/// Обработка '@'-сигила ключевых слов (макросов из списка keywords) при форматировании:
///   Remove — убрать ведущий '@' (напр. `if` → `if`);
///   Add    — добавить ведущий '@' (напр. `if` → `if`);
///   None   — оставить как в исходнике.
/// X-macro — единый источник значений и их строковых имён (remove|add|none) для
/// .trust-format, `--keyword-sigil` и dumpConfig (строки генерируются автоматически).
#define KEYWORD_SIGIL_LIST(M) \
    M(Remove, "remove")       \
    M(Add, "add")             \
    M(None, "none")

enum class KeywordSigil {
#define TRUST_KS_ENUM(NAME, str) NAME,
    KEYWORD_SIGIL_LIST(TRUST_KS_ENUM)
#undef TRUST_KS_ENUM
};

/// Строковое представление режима (remove|add|none) для .trust-format/dump/CLI.
constexpr std::string_view keywordSigilToString(KeywordSigil s) noexcept {
    switch (s) {
#define TRUST_KS_STR(NAME, str) \
    case KeywordSigil::NAME:    \
        return str;
        KEYWORD_SIGIL_LIST(TRUST_KS_STR)
#undef TRUST_KS_STR
    }
    return "remove"; // недостижимо; безопасный дефолт
}

/// Разбирает режим из строки (remove|add|none); false — неизвестное значение (no silent fallback).
inline bool keywordSigilFromString(std::string_view v, KeywordSigil& out) noexcept {
#define TRUST_KS_PARSE(NAME, str) \
    if (v == str) {               \
        out = KeywordSigil::NAME; \
        return true;              \
    }
    KEYWORD_SIGIL_LIST(TRUST_KS_PARSE)
#undef TRUST_KS_PARSE
    return false;
}

/// Настройки проекта (раскладка форматирования + список контрольных ключевых слов).
struct FormatOptions {
    int tab_size = 4;                 ///< ширина отступа (в пробелах)
    bool use_spaces = true;           ///< true — отступ пробелами; false — табами
    int max_line_width = 120;         ///< максимальная ширина строки (для inline-списков)
    bool insert_final_newline = true; ///< добавлять перевод строки в конце файла
    bool preserve_blank_lines = true; ///< сохранять пустые строки (до 2 подряд)
    /// Имена макросов (без ведущего '@' и с ним), обрабатываемые как контрольные ключевые слова
    /// (пробел перед '(', распознавание блока перед '{'). Из .trust-format `Keywords:` и/или CLI.
    std::vector<std::string> keywords;
    /// Обработка '@'-сигила ключевых слов (см. KeywordSigil). Из .trust-format `KeywordSigil:` и/или CLI.
    KeywordSigil keyword_sigil = KeywordSigil::Remove;
};

/// Результат загрузки конфигурации `.trust-format` (классические настройки + keywords).
struct FormatConfig {
    bool ok = false;   ///< успех парсинга (неизвестный ключ/ошибка формата → false)
    std::string error; ///< текст ошибки (непусто при !ok)
    FormatOptions opts;
};

/// Ищет файл `.trust-format` в каталоге исходника и выше (по направлению к корню),
/// как clang-format ищет `.clang-format`. Возвращает путь к найденному файлу или пустую строку.
[[nodiscard]] std::string findConfig(std::string_view startDir);

/// Читает конфиг из файла. При неудаче чтения/парсинга ok=false и error.
[[nodiscard]] FormatConfig loadConfig(const std::string& path);

/// Парсит конфиг из текста (формат `.clang-format`: `Key: Value`, комментарии '#', опц. '---').
[[nodiscard]] FormatConfig parseConfig(std::string_view text);

/// Сериализует настройки в формат `.trust-format` с дефолтными значениями и комментариями
/// (аналог `clang-format -dump-config`). Используется для `trustc --format-dump-config`.
[[nodiscard]] std::string dumpConfig(const FormatOptions& opts = {});

/// Разбивает список имён (запятая-разделение, допускается ведущий '@') в вектор.
[[nodiscard]] std::vector<std::string> splitKeywordList(std::string_view list);

} // namespace trust::config