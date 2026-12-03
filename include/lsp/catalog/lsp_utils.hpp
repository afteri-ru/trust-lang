#pragma once

// Общие вспомогательные функции LSP, используемые сервисами hover/navigation
// и TrustLsp. Не имеют состояния.

#include "lsp/catalog/lsp_options.hpp"

#include "symbols/reference_index.hpp"
#include "sourcemap/mapper.hpp"
#include "utils/error.hpp"
#include "utils/strings.hpp"
#include "utils/utils.hpp"

#include <nlohmann/json.hpp>

#include <cstddef>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace trust {
namespace lsp {

// Ссылка под курсором (по проекции семантики): диапазон объявления-цели в writer-домене.
// Сравниваются индексы входных файлов и offsets: у входных файлов writer/reader offset совпадают
// (сдвиг prepend существует только у выходных файлов).
inline std::optional<trust::MapperRange> findReferenceTarget(const trust::ReferenceIndex& references, const trust::SourceMapReader::Location& loc) {
    for (const trust::SymbolReference& reference : references) {
        if (reference.ref.begin.fileIdx().isOutput() || reference.ref.begin.fileIdx().as_index() != loc.fileIdx().as_index()) {
            continue;
        }
        if (loc.offset() >= reference.ref.begin.offset() && loc.offset() <= reference.ref.end.offset()) {
            return reference.decl;
        }
    }
    return std::nullopt;
}

// Путь входного файла source map в абсолютной форме: имена нормализованы относительно
// baseDirectory компиляции (в LSP это каталог проекта), поэтому относительное имя
// разрешается от projectDir, а не от CWD процесса.
inline std::string inputFilePath(const trust::SourceMapReader& reader, trust::ReaderFile file, const std::string& projectDir) {
    const std::string_view name = reader.filename(file);
    EXPECT(!name.empty() && "source map input file must have a name");
    return trust::utils::resolvePath(std::string(name), projectDir);
}

// ─── Позиции LSP: `character` — UTF-16 code units, а смещения в буфере — байты UTF-8 ───
// Конверсия UTF-16 ↔ UTF-8 — ЕДИНСТВЕННАЯ реализация в `utils/strings/strings_utf8.hpp`;
// здесь только LSP-семантика Position (0-based line/character) поверх неё.

/// Границы строки `line` (0-based): offset начала и содержимое без терминатора.
/// Строки разделены '\n'; '\r' перед ним в содержимое не входит. Строка за концом текста —
/// пустое содержимое в его конце.
inline std::pair<std::size_t, std::string_view> lineView(std::string_view text, int line) noexcept {
    std::size_t start = 0;
    for (int i = 0; i < line; ++i) {
        const std::size_t nl = text.find('\n', start);
        if (nl == std::string_view::npos) {
            start = text.size();
            break;
        }
        start = nl + 1;
    }
    const std::size_t nl = text.find('\n', start);
    std::string_view content = text.substr(start, nl == std::string_view::npos ? std::string_view::npos : nl - start);
    if (!content.empty() && content.back() == '\r') {
        content.remove_suffix(1);
    }
    return {start, content};
}

// LSP Position (0-based, UTF-16) → байтовый offset в тексте документа; позиция за концом строки
// клампится к её концу.
inline std::size_t positionToOffset(std::string_view text, int line, int character) noexcept {
    const auto [start, content] = lineView(text, line);
    return start + static_cast<std::size_t>(trust::utils::utf16ToByteOffset(content, character));
}

// LSP Range всего документа: от (0,0) до конца; `character` конца — UTF-16 units последней строки.
inline nlohmann::json fullDocumentUtf16Range(std::string_view text) {
    int lineCount = 0;
    for (const char c : text) {
        if (c == '\n') {
            ++lineCount;
        }
    }
    const std::string_view lastLine = lineView(text, lineCount).second;
    return {{"start", {{"line", 0}, {"character", 0}}},
            {"end", {{"line", lineCount}, {"character", trust::utils::byteOffsetToUtf16(lastLine, static_cast<int>(lastLine.size()))}}}};
}

// Location → LSP Position (0-based).
inline nlohmann::json locationToLspPosition(const trust::SourceMapReader& reader, trust::SourceMapReader::Location loc) {
    auto lc = reader.lineColumn(loc);
    return {{"line", static_cast<int>(lc.line) - 1}, {"character", static_cast<int>(lc.column) - 1}};
}

// Range → LSP Range.
inline nlohmann::json rangeToLspRange(const trust::SourceMapReader& reader, trust::SourceMapReader::Range range) {
    return {{"start", locationToLspPosition(reader, range.begin)}, {"end", locationToLspPosition(reader, range.end)}};
}

// Построение file:// URI с фрагментом из SourceMapReader::rangeToFragmentString.
inline std::string makeFragmentUri(const trust::SourceMapReader& reader, const std::string& basePath, trust::SourceMapReader::Range range) {
    std::string uri = trust::utils::filePathToUri(basePath);
    return uri + "#" + reader.rangeToFragmentString(range);
}

// Форматирование Range для трассировки: "path:line:col–line:col [текст]".
inline std::string formatRange(const trust::SourceMapReader& reader, trust::SourceMapReader::Range range, const std::string& filePath) {
    if (range.isInvalid()) {
        return filePath + ":<invalid>";
    }
    auto b = reader.lineColumn(range.begin);
    auto e = reader.lineColumn(range.end);
    std::string text;
    try {
        text = std::string(reader.textOf(range));
    } catch (...) {
        text = "<no text>";
    }
    return std::format("{}:{}:{}-{}:{} [{}]", filePath, b.line, b.column, e.line, e.column, text);
}

// stderr-лог (только при opts_.trace), как в TrustLsp::log.
inline void lspLog(const LspOptions& opts, const std::string& msg) {
    if (opts.trace) {
        trust::errs() << "trust-lsp: " << msg << "\n";
    }
}

// Безусловная запись в stderr (видна в канале LSP), независимо от --trace.
// Для ВНУТРЕННИХ ошибок обработчиков: причина падения всегда фиксируется в выводе сервера,
// а ответ клиенту — LSP-ошибка (kLspInternalErrorCode), а не пустой результат: сбой не
// маскируется «нет вариантов/нечего форматировать».
inline void lspReportHandlerError(const std::string& what) {
    trust::errs() << "trust-lsp: " << what << "\n";
}

} // namespace lsp
} // namespace trust
