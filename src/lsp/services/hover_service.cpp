#include "lsp/services/hover_service.hpp"

#include "lsp/catalog/lsp_utils.hpp"
#include "lsp/lsp_protocol.h"
#include "lsp/services/completion.h"
#include "symbols/symbol_index.hpp"
#include "utils/strings.hpp"
#include "utils/utils.hpp"

#include "session/context.hpp"

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

using json = nlohmann::json;
using trust::utils::uriToFilePath;

namespace trust {
namespace lsp {
namespace hover {

namespace {

/// Док макроса для конкретного файла — из хранилища прогона (Context файла): predef/DSL-сидинг,
/// `##`-доки и прагма-переопределения. `nullopt` — прогона для файла нет (документ ещё не
/// транспилировался); пустой view — прогон есть, но дока по ключу нет. Состояния различимы:
/// «кэша нет» не выдаётся за «документации нет» ([diag.fail-closed]).
std::optional<std::string_view> fileMacroDoc(const DocumentManager& documents, const std::string& trustFilePath, std::string_view key) {
    const auto cacheIt = documents.sourceCache().find(trustFilePath);
    if (cacheIt == documents.sourceCache().end() || !cacheIt->second.sourceMap) {
        return std::nullopt;
    }
    const std::string_view* doc = cacheIt->second.sourceMap->macroDoc(key);
    return doc != nullptr ? std::optional<std::string_view>(*doc) : std::optional<std::string_view>(std::string_view{});
}

} // namespace

nlohmann::json buildHoverContents(const trust::SourceMapReader& reader, bool isCppRequest, const trust::SourceMapReader::Location& cursorLoc,
                                  const std::string& hoverText, const std::string& hoverLang, const std::string& trustFilePath, const std::string& cppFilePath,
                                  LspOptions& opts) {
    json hoverContents = json::array();

    // Базовый блок с кодом противоположной стороны
    hoverContents.push_back("```" + hoverLang + "\n" + hoverText + "\n```");

    // Путь к сохранённому dsl.src выводится из каталога .cppt (dsl.src сохраняется
    // в <каталог cppt>/stdlib/dsl.src). Если файла на диске нет (tempDir не задан) - ссылка «Macro:» не выводится.
    std::string dslFilePath;
    {
        std::filesystem::path dslPath = std::filesystem::path(cppFilePath).parent_path() / "stdlib" / "dsl.src";
        if (std::filesystem::exists(dslPath)) {
            dslFilePath = std::filesystem::absolute(dslPath).string();
        }
    }

    // Пытаемся выделить слово под курсором
    auto maybeWord = reader.wordAt(cursorLoc);
    if (!maybeWord.has_value()) {
        return hoverContents; // курсор не на идентификаторе - базовый ховер достаточен
    }
    const std::string& word = *maybeWord;

    if (!isCppRequest) {
        auto maybeName = reader.outNameOf(cursorLoc, word);
        if (maybeName.has_value() && !maybeName->macroDefRange.has_value()) {
            const auto& targetRange = maybeName->rangeMap.to;
            std::string targetUri = makeFragmentUri(reader, cppFilePath, targetRange);
            hoverContents.push_back("[→ C++: " + maybeName->fromName + "](" + targetUri + ")");
        } else {
            if (maybeName.has_value() && maybeName->macroDefRange.has_value()) {
                const auto& defRange = *maybeName->macroDefRange;
                if (!dslFilePath.empty() && !defRange.isInvalid() && !defRange.begin.fileIdx().isOutput()) {
                    std::string targetUri = makeFragmentUri(reader, dslFilePath, defRange);
                    hoverContents.push_back("[Macro: " + maybeName->fromName + "](" + targetUri + ")");
                    lspLog(opts, "    macro hover def-link: " + formatRange(reader, defRange, dslFilePath));
                }
            }
            auto maybeStmt = reader.mappingAt(cursorLoc);
            if (maybeStmt.has_value() && !maybeStmt->entry.to.isInvalid() && maybeStmt->entry.to.begin.fileIdx().isOutput()) {
                std::string_view cppText = reader.textOf(maybeStmt->entry.to);
                std::string targetUri = makeFragmentUri(reader, cppFilePath, maybeStmt->entry.to);
                hoverContents.push_back("[→ C++: " + std::string(cppText) + "](" + targetUri + ")");
            }
        }
    } else {
        auto maybeName = reader.trustNameOf(cursorLoc, word);
        if (maybeName.has_value()) {
            const auto& targetRange = maybeName->rangeMap.from;
            std::string targetUri = makeFragmentUri(reader, trustFilePath, targetRange);
            hoverContents.push_back("[← Trust: " + maybeName->toName + "](" + targetUri + ")");
        } else {
            auto maybeStmt = reader.mappingAt(cursorLoc);
            if (maybeStmt.has_value() && !maybeStmt->entry.to.isInvalid() && !maybeStmt->entry.to.begin.fileIdx().isOutput()) {
                std::string_view srcText = reader.textOf(maybeStmt->entry.to);
                std::string targetUri = makeFragmentUri(reader, trustFilePath, maybeStmt->entry.to);
                hoverContents.push_back("[← Trust: " + std::string(srcText) + "](" + targetUri + ")");
            }
        }
    }

    return hoverContents;
}

// Документация объявления/макроса из SymbolIndex. Под курсором ССЫЛКА → документ РАЗРЕШЁННОГО
// объявления (проекция семантики); иначе (курсор на объявлении) — все видимые одноимённые
// кандидаты, выбор одного из них был бы произвольным. Возвращает true, если что-то добавлено.
bool appendDeclarationDocumentation(DocumentManager& documents, const trust::SourceMapReader& reader, const trust::SourceMapReader::Location& loc,
                                    const std::string& trustFilePath, json& hoverContents) {
    auto cacheIt = documents.sourceCache().find(trustFilePath);
    if (cacheIt == documents.sourceCache().end() || !cacheIt->second.model.has_value()) {
        return false;
    }
    const trust::SemanticModel& model = *cacheIt->second.model;
    auto word = reader.wordAt(loc);
    if (!word.has_value()) {
        return false;
    }
    const std::string key = std::string(trust::utils::stripLeadingSigil(*word));
    const trust::VisibilitySites visibility{model.mainModuleIndex(), &model.importSites(), &model.reExports()};
    const std::optional<trust::MapperRange> refTarget = findReferenceTarget(model.references(), loc);
    std::vector<const trust::SymbolInfo*> documented;
    for (const auto& si : model.symbols()) {
        if (si.documentation.empty()) {
            continue;
        }
        if (refTarget.has_value()) {
            // Точное объявление: ссылка разрешилась именно в этот узел.
            if (si.nameRange.isInvalid() || si.nameRange.begin.fileIdx().as_index() != refTarget->begin.fileIdx().as_index() ||
                refTarget->begin.offset() < si.nameRange.begin.offset() || refTarget->begin.offset() > si.nameRange.end.offset()) {
                continue;
            }
        } else if (trust::utils::stripLeadingSigil(si.name) != key) {
            continue;
        }
        if (si.isMacro ? !trust::isMacroVisible(si, model.mainModuleIndex()) : !trust::isSymbolVisible(si, visibility)) {
            continue; // чужая/скрытая маской сущность: её контракт к этому сайту не относится
        }
        documented.push_back(&si);
    }
    bool docFound = false;
    for (const trust::SymbolInfo* si : documented) {
        // Имя для отображения: DSL-макросы хранятся в индексе с голым именем ('func'), а в коде
        // записываются с сиглом ('func'). Если пользователь написал имя с сиглом (@/%/$),
        // а имя символа хранится без него - восстанавливаем сигл для отображения.
        const std::string_view wv = *word;
        const char sigil = (!wv.empty() && (wv[0] == '@' || wv[0] == '%' || wv[0] == '$')) ? wv[0] : '\0';
        std::string disp(si->name);
        if (sigil && !disp.empty() && disp[0] != '@' && disp[0] != '%' && disp[0] != '$') {
            disp = std::string(1, sigil) + disp;
        }
        if (!si->namespacePath.empty()) {
            disp = trust::utils::qualifyTrustName(si->namespacePath, disp);
        }
        hoverContents.insert(hoverContents.begin(), "**" + disp + "**\n\n```trust\n" + std::string(si->documentation) + "\n```");
        docFound = true;
    }
    if (!refTarget.has_value() && documented.size() > 1) {
        hoverContents.insert(hoverContents.begin(), "⚠ name `" + std::string(*word) + "` has " + std::to_string(documented.size()) +
                                                        " visible declarations; qualify the reference to pick one");
    }
    // Макросы без source map (напр. func, @_..._) - док у владельца прогона (Context файла).
    if (!refTarget.has_value() && !docFound) {
        const std::optional<std::string_view> doc = fileMacroDoc(documents, trustFilePath, key);
        if (doc && !doc->empty()) {
            hoverContents.insert(hoverContents.begin(), "**" + *word + "**\n\n```trust\n" + std::string(*doc) + "\n```");
            return true;
        }
    }
    return docFound;
}

void handleHover(trust::transport::Transport& transport, DocumentManager& documents, LspOptions& opts, const json& req) {
    json id = req.value("id", json());

    json params = req.value("params", json());
    std::string uri = params.value("textDocument", json()).value("uri", "");
    json position = params.value("position", json());
    int line = position.value("line", 0);
    int character = position.value("character", 0);

    std::string filePath = uriToFilePath(uri);
    lspLog(opts, "handleHover: " + filePath + " line=" + std::to_string(line) + " col=" + std::to_string(character));

    std::string err;
    auto cr = documents.getCachedReader(filePath, err);
    if (!cr.reader) {
        if (!err.empty()) {
            lspLog(opts, "  " + err);
            // Не отправляем LSP ошибку - показываем информационный ховер
            json hoverContents = json::array();
            hoverContents.push_back("```txt\n" + err + "\n```");
            sendLspResponse(transport, id, {{"contents", hoverContents}});
        } else {
            // C++ файл не из кеша - не наш файл, просто пустой ответ
            sendLspResponse(transport, id, {{"contents", json::array()}});
        }
        return;
    }

    const auto& reader = *cr.reader;
    trust::ReaderFile queryIdx = cr.isCppRequest ? cr.cppReaderIdx : cr.trustReaderIdx;
    trust::SourceMapReader::Location loc = reader.lspToLocation(queryIdx, line, character);

    auto maybeMap = reader.mappingAt(loc);
    if (!maybeMap.has_value()) {
        // Ссылка без маппинга оператора (напр. top-level инициализатор): документ РАЗРЕШЁННОГО
        // объявления берётся из проекции семантики; C++-блок не добавляется.
        if (!cr.isCppRequest) {
            json contents = json::array();
            if (appendDeclarationDocumentation(documents, reader, loc, filePath, contents)) {
                sendLspResponse(transport, id, json{{"contents", contents}});
                return;
            }
        }
        // Макрос (напр. `func`) или предопределённый @_..._ не имеет source map, но его док есть
        // у владельца прогона (Context файла).
        // Для позиции ССЫЛКИ док берётся только из объявления (макрос с тем же именем не подменяет).
        bool referenceUnderCursor = false;
        if (!cr.isCppRequest) {
            auto cacheIt = documents.sourceCache().find(filePath);
            referenceUnderCursor = cacheIt != documents.sourceCache().end() && cacheIt->second.model.has_value() &&
                                   findReferenceTarget(cacheIt->second.model->references(), loc).has_value();
        }
        if (!cr.isCppRequest && !referenceUnderCursor) {
            auto word = reader.wordAt(loc);
            if (word.has_value()) {
                const std::string key = std::string(trust::utils::stripLeadingSigil(*word));
                const std::optional<std::string_view> doc = fileMacroDoc(documents, filePath, key);
                if (doc && !doc->empty()) {
                    json hoverContents = json::array();
                    hoverContents.push_back("**" + *word + "**\n\n```trust\n" + std::string(*doc) + "\n```");
                    sendLspResponse(transport, id, json{{"contents", hoverContents}});
                    return;
                }
            }
        }
        lspLog(opts, "  no mapping found for hover");
        sendLspResponse(transport, id, json{{"contents", json::array()}});
        return;
    }

    const auto& rangeMap = maybeMap->entry;
    // Показываем противоположную сторону (куда маппится)
    const auto& targetRange = rangeMap.to;
    std::string_view text = reader.textOf(targetRange);
    lspLog(opts, "  hover: from " + formatRange(reader, rangeMap.from, filePath) + "  ->  " +
                     formatRange(reader, rangeMap.to, cr.isCppRequest ? documents.cppToTrustCache().at(filePath) : filePath));

    // Определяем язык для подсветки
    bool showCpp = !targetRange.begin.fileIdx().isOutput();
    std::string lang = showCpp ? "trust" : "cpp";

    // trustFilePath и cppFilePath для buildHoverContents
    std::string trustFilePath = cr.isCppRequest ? documents.cppToTrustCache().at(filePath) : filePath;
    std::string cppFilePath = documents.sourceCache().at(trustFilePath).cppFilePath;

    json hoverContents = buildHoverContents(reader, cr.isCppRequest, loc, std::string(text), lang, trustFilePath, cppFilePath, opts);

    // Добавляем fixit-предложения из диагностик, если курсор внутри их диапазона
    {
        auto cacheIt = documents.sourceCache().find(trustFilePath);
        if (cacheIt != documents.sourceCache().end()) {
            const auto* ctx = cacheIt->second.sourceMap.get(); // Context для lineColumn конверсии
            const auto& diagnostics = ctx->diag().diagnostics();
            for (const auto& entry : diagnostics) {
                if (entry.fixits.empty() || entry.range.begin.isInvalid()) {
                    continue;
                }
                if (entry.range.begin.fileIdx().isOutput()) {
                    continue;
                }
                auto beginLC = ctx->source().lineColumn(entry.range.begin);
                auto endLC = !entry.range.end.isInvalid() && entry.range.begin.fileIdx() == entry.range.end.fileIdx()
                                 ? ctx->source().lineColumn(entry.range.end)
                                 : beginLC;
                int diagStartLine = static_cast<int>(beginLC.line) - 1;
                int diagStartChar = static_cast<int>(beginLC.column) - 1;
                int diagEndLine = static_cast<int>(endLC.line) - 1;
                int diagEndChar = static_cast<int>(endLC.column) - 1;

                if ((line > diagStartLine || (line == diagStartLine && character >= diagStartChar)) &&
                    (line < diagEndLine || (line == diagEndLine && character <= diagEndChar))) {
                    for (const auto& fixit : entry.fixits) {
                        hoverContents.push_back("_Fix: `" + fixit.replacement + "`_");
                    }
                }
            }
        }
    }

    if (!cr.isCppRequest) {
        appendDeclarationDocumentation(documents, reader, loc, trustFilePath, hoverContents);
    }

    json result = {{"contents", hoverContents}};
    sendLspResponse(transport, id, result);
    lspLog(opts, "  hover built with " + std::to_string(hoverContents.size()) + " element(s)");
}

} // namespace hover
} // namespace lsp
} // namespace trust
