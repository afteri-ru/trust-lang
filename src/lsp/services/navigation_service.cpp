#include "lsp/services/navigation_service.hpp"

#include "lsp/catalog/lsp_utils.hpp"
#include "lsp/lsp_protocol.h"
#include "utils/utils.hpp"

using json = nlohmann::json;
using trust::utils::uriToFilePath;

namespace trust {
namespace lsp {
namespace navigation {

void handleDefinition(trust::transport::Transport& transport, DocumentManager& documents, LspOptions& opts, const json& req) {
    json id = req.value("id", json());

    json params = req.value("params", json());
    std::string uri = params.value("textDocument", json()).value("uri", "");
    json position = params.value("position", json());
    int line = position.value("line", 0);
    int character = position.value("character", 0);

    std::string filePath = uriToFilePath(uri);
    lspLog(opts, "handleDefinition: " + filePath + " line=" + std::to_string(line) + " col=" + std::to_string(character));

    std::string err;
    auto cr = documents.getCachedReader(filePath, err);
    if (!cr.reader) {
        if (!err.empty()) {
            lspLog(opts, "  " + err);
        }
        sendLspResponse(transport, id, json());
        return;
    }

    const auto& reader = *cr.reader;
    trust::ReaderFile queryIdx = cr.isCppRequest ? cr.cppReaderIdx : cr.trustReaderIdx;
    trust::SourceMapReader::Location loc = reader.lspToLocation(queryIdx, line, character);

    // Ссылка → объявление (проекция семантики). Работает и для чужого модуля: цель — диапазон
    // объявления во ВХОДНОМ файле этой же компиляции.
    if (!cr.isCppRequest) {
        auto cacheIt = documents.sourceCache().find(filePath);
        if (cacheIt != documents.sourceCache().end() && cacheIt->second.model.has_value()) {
            if (const auto target = findReferenceTarget(cacheIt->second.model->references(), loc)) {
                const std::string targetPath = inputFilePath(reader, trust::ReaderFile::from(target->begin.fileIdx()), opts.projectDir);
                const trust::SourceMapReader::Range targetRange{trust::SourceMapReader::Location(target->begin), trust::SourceMapReader::Location(target->end)};
                json lspLocation = {{"uri", makeFragmentUri(reader, targetPath, targetRange)}, {"range", rangeToLspRange(reader, targetRange)}};
                sendLspResponse(transport, id, lspLocation);
                lspLog(opts, "  definition (reference): " + formatRange(reader, targetRange, targetPath));
                return;
            }
        }
    }

    auto maybeMap = reader.mappingAt(loc);
    if (!maybeMap.has_value()) {
        lspLog(opts, "  no mapping found for definition");
        sendLspResponse(transport, id, json());
        return;
    }

    const auto& rangeMap = maybeMap->entry;
    // Для definition нужна целевая сторона (куда перейти)
    const auto& targetRange = rangeMap.to;

    // Определяем целевой файл
    trust::ReaderFile targetFile = targetRange.begin.fileIdx();
    std::string targetPath;
    if (targetFile.isOutput()) {
        targetPath = documents.sourceCache().at(cr.isCppRequest ? documents.cppToTrustCache().at(filePath) : filePath).cppFilePath;
    } else if (targetFile == queryIdx) {
        targetPath = filePath; // диапазон принадлежит самому запрошенному файлу (сравнение raw: input≠output)
    } else {
        // Диапазон принадлежит ДРУГОМУ входному файлу карты (модуль-владелец): путь берётся из карты,
        // а не из документа запроса ([artifacts.source-map]: навигация из `<enc>.hppt` в `.src` владельца).
        targetPath = inputFilePath(reader, targetFile, opts.projectDir);
    }

    std::string targetUri = makeFragmentUri(reader, targetPath, targetRange);

    json lspLocation = {{"uri", targetUri}, {"range", rangeToLspRange(reader, targetRange)}};
    sendLspResponse(transport, id, lspLocation);
    lspLog(opts, "  definition: from " + formatRange(reader, rangeMap.from, filePath) + "  ->  " + formatRange(reader, rangeMap.to, targetPath));
}

void handleDocumentLink(trust::transport::Transport& transport, DocumentManager& documents, LspOptions& opts, const json& req) {
    json id = req.value("id", json());

    json params = req.value("params", json());
    std::string uri = params.value("textDocument", json()).value("uri", "");

    std::string filePath = uriToFilePath(uri);
    lspLog(opts, "handleDocumentLink: " + filePath);

    std::string err;
    auto cr = documents.getCachedReader(filePath, err);
    if (!cr.reader) {
        if (!err.empty()) {
            lspLog(opts, "  " + err);
        }
        sendLspResponse(transport, id, json::array());
        return;
    }

    const auto& reader = *cr.reader;

    std::string trustFilePath = cr.isCppRequest ? documents.cppToTrustCache().at(filePath) : filePath;
    const CachedSource& cs = documents.sourceCache().at(trustFilePath);

    json links = json::array();

    if (cr.isCppRequest) {
        size_t backwardCount = 0;
        std::vector<trust::SourceMapReader::RangeMap> backward;
        reader.forEachMapping(trust::SourceMapReader::MappingDirection::kBackward, [&](const trust::SourceMapReader::RangeMap& entry) {
            ++backwardCount;
            backward.push_back(entry);
        });
        lspLog(opts, "  [cpp→trust] backward-mappings total=" + std::to_string(backwardCount) + " cppReaderIdx=" + std::to_string(cr.cppReaderIdx.as_index()));
        for (const auto& entry : backward) {
            const auto& outRange = entry.from;
            if (outRange.begin.fileIdx() != cr.cppReaderIdx) {
                continue;
            }
            const auto& trustRange = entry.to;
            std::string targetUri = makeFragmentUri(reader, trustFilePath, trustRange);
            json link = {{"range", rangeToLspRange(reader, outRange)}, {"target", targetUri}};
            links.push_back(std::move(link));
            lspLog(opts, "    cpp link: " + formatRange(reader, outRange, filePath) + "  ->  " + formatRange(reader, trustRange, trustFilePath));
        }

        reader.forEachNameMapping([&](const trust::SourceMapReader::NameMap& nameMap) {
            const auto& toRange = nameMap.rangeMap.to;
            if (toRange.begin.fileIdx() != cr.cppReaderIdx) {
                return;
            }
            std::string targetUri = makeFragmentUri(reader, trustFilePath, nameMap.rangeMap.from);
            json link = {{"range", rangeToLspRange(reader, toRange)}, {"target", targetUri}};
            links.push_back(std::move(link));
            lspLog(opts, "    cpp name-link: " + formatRange(reader, toRange, filePath) + "  ->  " + formatRange(reader, nameMap.rangeMap.from, trustFilePath));
        });
    } else {
        std::vector<trust::SourceMapReader::RangeMap> mappings = reader.mappingsFrom(cr.trustReaderIdx);
        lspLog(opts,
               "  [trust→cpp] forward-mappings total=" + std::to_string(mappings.size()) + " trustReaderIdx=" + std::to_string(cr.trustReaderIdx.as_index()));
        for (const auto& mapping : mappings) {
            const auto& trustRange = mapping.from;
            const auto& outRange = mapping.to;
            if (outRange.begin.fileIdx().isOutput()) {
                std::string targetUri = makeFragmentUri(reader, cs.cppFilePath, outRange);
                json link = {{"range", rangeToLspRange(reader, trustRange)}, {"target", targetUri}};
                links.push_back(std::move(link));
                lspLog(opts, "    trust link: " + formatRange(reader, trustRange, filePath) + "  ->  " + formatRange(reader, outRange, cs.cppFilePath));
            }
        }

        reader.forEachNameMapping([&](const trust::SourceMapReader::NameMap& nameMap) {
            const auto& fromRange = nameMap.rangeMap.from;
            if (fromRange.begin.fileIdx() != cr.trustReaderIdx) {
                return;
            }
            std::string targetUri = makeFragmentUri(reader, cs.cppFilePath, nameMap.rangeMap.to);
            json link = {{"range", rangeToLspRange(reader, fromRange)}, {"target", targetUri}};
            links.push_back(std::move(link));
            lspLog(opts,
                   "    trust name-link: " + formatRange(reader, fromRange, filePath) + "  ->  " + formatRange(reader, nameMap.rangeMap.to, cs.cppFilePath));
        });
    }

    // Убираем ссылки, чей диапазон - строгое надмножество другого диапазона
    if (links.size() > 1) {
        auto posLE = [](const json& a, const json& b) -> bool {
            return a["line"].get<int>() < b["line"].get<int>() ||
                   (a["line"].get<int>() == b["line"].get<int>() && a["character"].get<int>() <= b["character"].get<int>());
        };
        auto contains = [&](const json& outer, const json& inner) -> bool {
            return posLE(outer["start"], inner["start"]) && posLE(inner["end"], outer["end"]);
        };
        json filtered = json::array();
        for (const auto& link : links) {
            bool isSuperset = false;
            for (const auto& other : links) {
                if (&link == &other) {
                    continue;
                }
                if (contains(link["range"], other["range"]) && !contains(other["range"], link["range"])) {
                    isSuperset = true;
                    break;
                }
            }
            if (!isSuperset) {
                filtered.push_back(link);
            }
        }
        links = std::move(filtered);
    }

    json result = links;
    sendLspResponse(transport, id, result);
    lspLog(opts, "  generated " + std::to_string(links.size()) + " document link(s)");
}

} // namespace navigation
} // namespace lsp
} // namespace trust
