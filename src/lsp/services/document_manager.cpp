#include "lsp/services/document_manager.hpp"

#include "lsp/catalog/lsp_utils.hpp"
#include "sourcemap/mapper.hpp"
#include "utils/utils.hpp"

#include <algorithm>
#include <filesystem>
#include <vector>

namespace trust {
namespace lsp {

void DocumentManager::didOpen(const nlohmann::json& req) {
    nlohmann::json params = req.value("params", nlohmann::json());
    std::string uri = params.value("textDocument", nlohmann::json()).value("uri", "");
    std::string filePath = trust::utils::uriToFilePath(uri);

    log("didOpen: " + filePath);

    if (!trust::SourceMapReader::isTrustFileExt(filePath)) {
        log("  skipped (not a trust source file)");
        return;
    }

    if (cppToTrustCache_.find(filePath) != cppToTrustCache_.end()) {
        log("  cpp file already cached via reverse cache");
        return;
    }

    pendingTranspile_.erase(filePath);

    std::string text = params.value("textDocument", nlohmann::json()).value("text", "");
    if (text.empty()) {
        log("  no buffer text in didOpen, reading from disk");
        auto code = trust::utils::FileIO::read<std::vector<char>>(filePath);
        if (!code) {
            // Пустой буфер вместо прочитанного файла означал бы «программа пуста» — это подмена
            // входных данных, а не отсутствие текста: транспиляцию не запускаем.
            log("  cannot read '" + filePath + "': transpilation skipped");
            return;
        }
        transpile_(filePath, std::string(code->data(), code->size()));
        publish_(uri);
    } else {
        openDocuments_[filePath] = text;
        transpile_(filePath, text);
        publish_(uri);
    }

    log("didOpen completed for " + filePath);
}

void DocumentManager::didClose(const nlohmann::json& req) {
    nlohmann::json params = req.value("params", nlohmann::json());
    std::string uri = params.value("textDocument", nlohmann::json()).value("uri", "");
    std::string filePath = trust::utils::uriToFilePath(uri);

    // Не удаляем sourceCache_ или cppToTrustCache_ при didClose - это ломало
    // hover/definition/documentLink при переключении вкладок и для C++ файлов.
    // Кэши живут до shutdown: актуализация — ре-анализ при didOpen/didChange.
    log("didClose ignored (cache preserved)");
}

void DocumentManager::didChange(const nlohmann::json& req) {
    nlohmann::json params = req.value("params", nlohmann::json());
    std::string uri = params.value("textDocument", nlohmann::json()).value("uri", "");
    std::string filePath = trust::utils::uriToFilePath(uri);

    if (!trust::SourceMapReader::isTrustFileExt(filePath)) {
        log("  skipped (not a trust source file)");
        return;
    }

    std::optional<std::string> newText = applyContentChanges(filePath, params.value("contentChanges", nlohmann::json::array()));
    if (!newText) {
        log("  cannot read '" + filePath + "': change dropped, buffer not replaced by empty text");
        return;
    }
    openDocuments_[filePath] = *newText;

    pendingTranspile_[filePath] = std::chrono::steady_clock::now();
    log("didChange: buffer updated for " + filePath + " (transpile deferred)");
}

std::optional<std::string> DocumentManager::applyContentChanges(const std::string& filePath, const nlohmann::json& contentChanges) {
    auto it = openDocuments_.find(filePath);
    std::string text;
    if (it != openDocuments_.end()) {
        text = it->second;
    } else {
        auto code = trust::utils::FileIO::read<std::vector<char>>(filePath);
        if (!code) {
            // Пустой буфер вместо прочитанного файла подменил бы входные данные.
            return std::nullopt;
        }
        text.assign(code->data(), code->size());
    }

    if (!contentChanges.is_array()) {
        return text;
    }

    for (const auto& ch : contentChanges) {
        if (ch.contains("range")) {
            const auto& range = ch["range"];
            size_t s =
                positionToOffset(text, range.value("start", nlohmann::json()).value("line", 0), range.value("start", nlohmann::json()).value("character", 0));
            size_t e =
                positionToOffset(text, range.value("end", nlohmann::json()).value("line", 0), range.value("end", nlohmann::json()).value("character", 0));
            if (e < s) {
                e = s;
            }
            text.replace(s, e - s, ch.value("text", ""));
        } else {
            text = ch.value("text", "");
        }
    }
    return text;
}

void DocumentManager::flushDocument(const std::string& filePath) {
    pendingTranspile_.erase(filePath);
    auto it = openDocuments_.find(filePath);
    if (it == openDocuments_.end()) {
        return;
    }

    std::optional<std::string> transpileErr = transpile_(filePath, it->second);
    if (transpileErr) {
        log("transpilation failed for " + filePath + ": " + *transpileErr + ", using previous cache");
    }
    publish_(trust::utils::filePathToUri(filePath));
}

void DocumentManager::putSource(std::string trustFilePath, CachedSource source) {
    sourceCache_[std::move(trustFilePath)] = std::move(source);
}

void DocumentManager::putReverseMapping(std::string generatedFilePath, std::string trustFilePath) {
    cppToTrustCache_[std::move(generatedFilePath)] = std::move(trustFilePath);
}

void DocumentManager::clearReverseMappingsFor(const std::string& trustFilePath) {
    for (auto it = cppToTrustCache_.begin(); it != cppToTrustCache_.end();) {
        if (it->second == trustFilePath) {
            it = cppToTrustCache_.erase(it);
        } else {
            ++it;
        }
    }
}

void DocumentManager::clearAll() {
    sourceCache_.clear();
    cppToTrustCache_.clear();
    openDocuments_.clear();
    pendingTranspile_.clear();
}

void DocumentManager::flushPendingTranspile() {
    if (pendingTranspile_.empty()) {
        return;
    }
    const auto now = std::chrono::steady_clock::now();
    std::vector<std::string> due;
    for (const auto& [path, t] : pendingTranspile_) {
        if (now - t >= std::chrono::milliseconds(kDebounceMs)) {
            due.push_back(path);
        }
    }
    // Порядок обхода `pendingTranspile_` (unordered_map) в артефакт не попадает: сортировка по
    // пути делает последовательность пере-транспиляций/публикаций детерминированной ([determinism.reproducibility]).
    std::sort(due.begin(), due.end());
    for (const auto& path : due) {
        flushDocument(path);
    }
}

DocumentManager::CachedReader DocumentManager::getCachedReader(const std::string& filePath, std::string& outError) {
    bool isCpp = false;
    std::string trustFilePath;

    auto cppIt = cppToTrustCache_.find(filePath);
    if (cppIt != cppToTrustCache_.end()) {
        trustFilePath = cppIt->second;
        isCpp = true;
        log("  getCachedReader: reverse-cache HIT  cppPath=" + filePath + " -> trustPath=" + trustFilePath);
    } else if (trust::SourceMapReader::isCppFileExt(filePath)) {
        log("  getCachedReader: cpp file NOT in reverse-cache (miss): " + filePath);
        outError = "";
        return {nullptr, trust::ReaderFile{0}, trust::ReaderFile{0}, false};
    } else {
        trustFilePath = filePath;
        log("  getCachedReader: trust file request: " + filePath);
    }

    if (trust::SourceMapReader::isInMemoryName(trustFilePath)) {
        outError = "in-memory source (no file on disk): " + trustFilePath;
        return {nullptr, trust::ReaderFile{0}, trust::ReaderFile{0}, false};
    }

    if (pendingTranspile_.find(trustFilePath) != pendingTranspile_.end()) {
        flushDocument(trustFilePath);
        if (isCpp && cppToTrustCache_.find(filePath) == cppToTrustCache_.end()) {
            outError = "generated artifact is not part of the current compilation: " + filePath;
            return {nullptr, trust::ReaderFile{0}, trust::ReaderFile{0}, false};
        }
    }

    auto it = sourceCache_.find(trustFilePath);
    if (it == sourceCache_.end()) {
        if (!isCpp && !trust::SourceMapReader::isCppFileExt(trustFilePath) && trustFilePath.find(".src") != std::string::npos) {
            std::optional<std::string> transpileErr;
            auto docIt = openDocuments_.find(trustFilePath);
            if (docIt != openDocuments_.end()) {
                transpileErr = transpile_(trustFilePath, docIt->second);
            } else {
                auto code = trust::utils::FileIO::read<std::vector<char>>(trustFilePath);
                if (!code) {
                    // Нет текста — нет прогона: пустой буфер подменил бы вход (fail-closed).
                    outError = "cannot read '" + trustFilePath + "'";
                    return {nullptr, trust::ReaderFile{0}, trust::ReaderFile{0}, false};
                }
                transpileErr = transpile_(trustFilePath, std::string(code->data(), code->size()));
            }
            if (transpileErr) {
                log("  auto-transpile on cache miss failed: " + *transpileErr);
            }
            it = sourceCache_.find(trustFilePath);
        }
    }
    if (it == sourceCache_.end()) {
        outError = "File not cached: " + filePath;
        return {nullptr, trust::ReaderFile{0}, trust::ReaderFile{0}, false};
    }

    const trust::SourceMapReader* reader = it->second.sourceMap->source().toReader();
    if (!reader) {
        outError = "Failed to get SourceMapReader";
        return {nullptr, trust::ReaderFile{0}, trust::ReaderFile{0}, false};
    }

    CachedReader result;
    result.reader = reader;
    result.trustReaderIdx = it->second.trustReaderIdx;
    result.cppReaderIdx = it->second.cppReaderIdx;
    if (isCpp) {
        // Запрос из КОНКРЕТНОГО сгенерированного артефакта (`.cppt`/`.hppt`): позиции резолвятся в
        // ЕГО ReaderFile (карта у артефактов общая, [artifacts.source-map]).
        const trust::ReaderFile requested = reader->findFile(std::filesystem::path(filePath).filename().string());
        // Обратный маппинг публикуется только для артефактов ЭТОГО прогона (clearReverseMappingsFor),
        // поэтому отсутствие файла в карте — нарушение инварианта, а не «нет навигации».
        EXPECT(!requested.isInvalid() && requested.isOutput() && "generated artifact of the current run must exist in the source map");
        result.cppReaderIdx = requested;
    }
    result.isCppRequest = isCpp;
    log("  getCachedReader: OK trustReaderIdx=" + std::to_string(it->second.trustReaderIdx.as_index()) +
        " cppReaderIdx=" + std::to_string(it->second.cppReaderIdx.as_index()) + " isCpp=" + (isCpp ? "1" : "0"));
    return result;
}

} // namespace lsp
} // namespace trust
