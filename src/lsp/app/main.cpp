// trust-lsp: Language Server для отображения и синхронизации Trust ↔ C++ кода

#include "lsp/lsp_protocol.h"
#include "lsp/catalog/trust_lsp.h"
#include "lsp/html_emit.h"
#include "pipeline/pipeline.hpp"
#include "pipeline/backend_loader.hpp"
#include "builddriver/build.hpp"
#include "utils/utils.hpp"

#include <iostream>
#include <iterator>
#include <memory>

int main(int argc, const char* argv[]) {
    trust::utils::installFaultHandler();
    // Backend plugins (libtrust-*.so) must be loaded before the first Context freezes the diag registry.
    [[maybe_unused]] trust::backend::BackendBootstrap backend_bootstrap;
    LspOptions opts = parseLspOptions(argc, argv);

    if (opts.help) {
        printLspUsage(argv[0]);
        return 0;
    }

    // ═══ Playground output modes (--json / --html) ═══
    // In-process транспиляция Trust → C++ + построчный source-map,
    // результат - JSON (live-контракт) или godbolt-стиль HTML-фрагмент.
    if (opts.mode == LspMode::Json || opts.mode == LspMode::Html) {
        std::string code;
        std::string fileName = opts.inputFile;
        if (opts.inputFile.empty() || opts.inputFile == "-") {
            code.assign(std::istreambuf_iterator<char>(std::cin), std::istreambuf_iterator<char>());
            fileName = "stdin.src";
        } else {
            auto data = trust::utils::FileIO::read<std::vector<char>>(opts.inputFile);
            if (!data) {
                trust::errs() << "trust-lsp: cannot open file: " << opts.inputFile << "\n";
                return 1;
            }
            code.assign(data->data(), data->size());
        }

        auto result = trust::lsp::transpileToResult(code, fileName, opts);
        if (opts.mode == LspMode::Json) {
            // --emit-build-dir: дополнительно собрать tar.gz build-каталога (без компиляции)
            // для скачиваемого архива. JSON-контракт в stdout не меняется; архив остаётся
            // на диске по пути <dir>/trust-lang-<версия>-generated.tar.gz.
            if (!opts.emitBuildDir.empty()) {
                std::string err;
                const std::string archive = trust::emitBuildDirArchive(code, opts.emitBuildDir, err);
                if (archive.empty()) {
                    trust::errs() << "trust-lsp: --emit-build-dir failed: " << err << "\n";
                    return 1;
                }
            }
            std::cout << trust::lsp::resultToJson(result) << "\n";
        } else {
            if (!opts.examplesDir.empty()) {
                opts.examples = trust::lsp::loadExamplesFromDir(opts.examplesDir);
            }
            const std::string monacoUrl = opts.monacoUrl.empty() ? trust::lsp::kDefaultMonacoUrl : opts.monacoUrl;
            std::cout << trust::lsp::resultToHtml(result, opts, monacoUrl, opts.serverUrl, opts.htmlFull);
        }
        return result.ok ? 0 : 1;
    }

    // ═══ Server mode ═══
    if (opts.mode == LspMode::Server) {
        int serverFd = trust::transport::createTcpServer(opts.port);
        if (serverFd < 0) {
            return 1;
        }

        int clientFd = trust::transport::acceptConnection(serverFd);
        ::close(serverFd);

        if (clientFd < 0) {
            return 1;
        }

        auto transport = std::make_unique<trust::transport::TcpTransport>(clientFd);
        TrustLsp server(*transport, opts);

        while (server.isRunning()) {
            try {
                // Сброс отложенных (debounce) пере-транспиляций
                server.flushPendingTranspile();
                // Ожидание ввода с таймаутом (чтобы периодически сбрасывать debounce)
                int r = transport->waitInput(50);
                if (r < 0) {
                    break;
                }
                if (r == 0) {
                    continue;
                }
                const LspPacket packet = readLspPacket(*transport);
                if (packet.status == LspPacketStatus::kNoData) {
                    break; // транспорт закрыт: цикл завершается
                }
                if (packet.status == LspPacketStatus::kMalformed) {
                    // Битый пакет — ошибка клиента, а не выход сервера.
                    sendLspError(*transport, nlohmann::json(), kLspParseErrorCode, "Parse error");
                    continue;
                }
                if (!packet.message.is_object()) {
                    sendLspError(*transport, nlohmann::json(), kLspInvalidRequestCode, "Invalid Request: message must be a JSON object");
                    continue;
                }
                if (packet.message.contains("id")) {
                    server.handleRequest(packet.message);
                } else {
                    server.handleNotification(packet.message);
                }
            } catch (const std::exception& e) {
                trust::errs() << "trust-lsp: FATAL ERROR (tcp): " << e.what() << "\n";
            } catch (...) {
                trust::errs() << "trust-lsp: FATAL ERROR (tcp): unknown exception\n";
            }
        }

        return 0;
    }

    // ═══ Interactive mode (stdin/stdout) ═══
    trust::errs() << "trust-lsp: starting in interactive mode\n"
                  << "  project-dir: " << (opts.projectDir.empty() ? "(cwd)" : opts.projectDir) << "\n";

    auto transport = std::make_unique<trust::transport::StdioTransport>();
    TrustLsp server(*transport, opts);

    while (server.isRunning()) {
        try {
            // Сброс отложенных (debounce) пере-транспиляций
            server.flushPendingTranspile();
            // Ожидание ввода с таймаутом (чтобы периодически сбрасывать debounce)
            int r = transport->waitInput(50);
            if (r < 0) {
                break;
            }
            if (r == 0) {
                continue;
            }

            const LspPacket packet = readLspPacket(*transport);
            if (packet.status == LspPacketStatus::kNoData) {
                break; // транспорт закрыт: цикл завершается
            }
            if (packet.status == LspPacketStatus::kMalformed) {
                // Битый пакет — ошибка клиента, а не выход сервера.
                sendLspError(*transport, nlohmann::json(), kLspParseErrorCode, "Parse error");
                continue;
            }
            if (!packet.message.is_object()) {
                sendLspError(*transport, nlohmann::json(), kLspInvalidRequestCode, "Invalid Request: message must be a JSON object");
                continue;
            }

            // requests have "id", notifications don't
            if (packet.message.contains("id")) {
                server.handleRequest(packet.message);
            } else {
                server.handleNotification(packet.message);
            }
        } catch (const std::exception& e) {
            trust::errs() << "trust-lsp: FATAL ERROR (interactive): " << e.what() << "\n";
            // Продолжаем цикл - сервер не должен упасть
        } catch (...) {
            trust::errs() << "trust-lsp: FATAL ERROR (interactive): unknown exception\n";
        }
    }

    trust::errs() << "trust-lsp: exiting\n";
    return 0;
}