#include "lsp/services/formatting_service.hpp"

#include "lsp/services/analysis_service.hpp"
#include "lsp/catalog/lsp_options.hpp"
#include "lsp/lsp_protocol.h"
#include "lsp/catalog/lsp_utils.hpp"

#include "session/context.hpp"
#include "sourcemap/mapper.hpp"
#include "sourcemap/protocol.hpp"
#include "driver/project_config.hpp"
#include "formatter/format.hpp"
#include "pipeline/pipeline.hpp"
#include "syntax/parser.h"
#include "syntax/parser_services.hpp"
#include "utils/ice.hpp"
#include "utils/utils.hpp"

#include <filesystem>

using json = nlohmann::json;
using trust::utils::uriToFilePath;

namespace trust {
namespace lsp {
namespace formatting {

namespace {

// Сбой форматирования — НАБЛЮДАЕМАЯ LSP-ошибка, а не «нет правок»: клиент обязан отличать
// «форматтер не смог» от «уже отформатировано» (тот же контракт, что у codeAction).
void sendFormattingError(trust::transport::Transport& transport, const json& id, const std::string& message) {
    lspReportHandlerError("formatting: " + message);
    sendLspError(transport, id, kLspInternalErrorCode, message);
}

} // namespace

void handleFormatting(trust::transport::Transport& transport, DocumentManager& documents, LspOptions& opts, const json& req) {
    json id = req.value("id", json());
    json params = req.value("params", json());
    std::string uri = params.value("textDocument", json()).value("uri", "");
    std::string filePath = uriToFilePath(uri);

    // Форматируем только Trust-файлы.
    if (!trust::SourceMapReader::isTrustFileExt(filePath)) {
        sendLspResponse(transport, id, json::array());
        return;
    }

    // Текст берём из буфера открытого документа (отражает несохранённые правки),
    // иначе — с диска.
    std::string text;
    auto it = documents.openDocuments().find(filePath);
    if (it != documents.openDocuments().end()) {
        text = it->second;
    } else {
        auto data = trust::utils::FileIO::read<std::vector<char>>(filePath);
        if (!data) {
            sendFormattingError(transport, id, "cannot read '" + filePath + "'");
            return;
        }
        text.assign(data->data(), data->size());
    }

    trust::config::FormatOptions fopts;
    // Резолвим .trust-format для документа (как clang-format ищет .clang-format).
    const std::string cfgPath = trust::config::findConfig(std::filesystem::path(filePath).parent_path().string());
    if (!cfgPath.empty()) {
        auto cfg = trust::config::loadConfig(cfgPath);
        if (cfg.ok) {
            fopts = cfg.opts;
        } else {
            // Битый .trust-format - не тихий fallback: сообщаем в stderr (видно в логе LSP),
            // но форматируем с дефолтом (внешний файл, а не инвариант - EXPECT прервал бы
            // форматирование из-за некорректной пользовательской настройки).
            trust::errs() << "trust-lsp: warning: invalid .trust-format '" << cfgPath << "', using defaults\n";
        }
    }

    // Эффективные keywords (дефолт dsl + .trust-format + CLI) — набор «ключевых слов» форматтера.
    // Загружаем dsl через Pipeline (уважает --dsl/--no-dsl из LSP-опций/pipelineArgs) и
    // регистрируем макросы из самого документа (для классификации контрактов/no-paren).
    // Context живёт до format(): Macro (shared_ptr в Context) не должен повиснуть.
    trust::Context macroCtx(opts.projectDir.empty() ? "." : opts.projectDir);
    try {
        // Применяем опции анализа ПО ИСТОЧНИКУ (шебанг vs окружение) по opts.shebangMode:
        // -W... и поведенческие флаги (--keywords, --solver-mode, -fsolver-loop-unroll).
        // Форматирование не публикует диагностики, поэтому ошибки опций только логируем.
        // Эффективные keywords для форматирования считываются из macroCtx.opts() ниже.
        {
            const std::vector<std::string> shebang = trust::lsp::extractShebangOptions(text);
            trust::lsp::applyAnalysisArgsBySource(
                macroCtx.opts(), opts.pipelineArgs, shebang, opts.shebangMode, [&opts](const std::string& msg, bool fromShebang) {
                    lspLog(opts, std::string("invalid ") + (fromShebang ? "shebang" : "environment") + " analysis options: " + msg);
                });
        }
        auto pipelineOpts = trust::lsp::analysis::lspOptsToPipelineOpts(opts);
        pipelineOpts.input_file = filePath;
        trust::Pipeline pipeline(macroCtx, pipelineOpts);
        fopts.keywords = pipeline.effectiveKeywords(); // загружает DSL в macroCtx.macro()
    } catch (const trust::ice::InternalCompilerError&) {
        throw; // ICE уже опубликован каналом; форматирование не должно его глотать
    } catch (const trust::FatalError&) {
        throw; // Fatal опубликован единой моделью диагностики ([diag.single-model])
    } catch (const std::exception& error) {
        // Сбой загрузки DSL — невалидное состояние форматтера: ответ обязан быть ошибкой запроса,
        // а не «деградированным» результатом с чужим набором keywords (MEMORY: сбой форматтера —
        // LSP-ошибка, а не пустой список правок; §5 — никакого fallback).
        lspLog(opts, std::string("formatting: DSL load failed: ") + error.what());
        sendFormattingError(transport, id, std::string("formatting: DSL load failed: ") + error.what());
        return;
    }

    // Форматтер подписывается на Macro::on_macro_kind, прогоняет парсинг ТЕКУЩЕГО файла (модули не
    // раскрываются — formatter-only режиму ModuleResolver не нужен).
    macroCtx.diag().setMinSeverity(trust::Severity::Fatal);
    trust::ParserServices parseServices = trust::makeParserServices(macroCtx);
    trust::Parser parser(parseServices);
    trust::formatter::FormatResult fres = trust::formatter::format(text, filePath, fopts, parser);
    if (!fres.ok) {
        // Лексическая/синтаксическая ошибка: форматировать нечего — это ошибка запроса,
        // а не «документ уже отформатирован» (пустой список правок был бы неотличим).
        sendFormattingError(transport, id, fres.error.empty() ? "source cannot be formatted" : fres.error);
        return;
    }
    if (fres.text == text) {
        // Уже отформатировано — пустой список правок.
        sendLspResponse(transport, id, json::array());
        return;
    }

    // Диапазон всего документа: `character` — UTF-16 code units (единый кодек lsp_utils).
    json range = fullDocumentUtf16Range(text);
    json edit = {{"range", range}, {"newText", fres.text}};
    sendLspResponse(transport, id, json::array({edit}));
}

} // namespace formatting
} // namespace lsp
} // namespace trust
