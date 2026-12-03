// Контракт textDocument/formatting: успех — массив правок (возможно пустой); нечитаемый документ
// и сбой загрузки DSL — LSP-ошибка (пустой массив неотличим от «уже отформатировано»).
#include "lsp/trust_lsp_test_fixture.hpp"

#include "lsp/services/document_manager.hpp"
#include "lsp/services/formatting_service.hpp"

#include <filesystem>
#include <fstream>
#include <string>

TEST(LspFormattingTest, UnreadableDocumentIsLspError) {
    MockLspTransport transport;
    LspOptions opts;
    trust::lsp::DocumentManager documents;
    const std::string path = "/tmp/trust_format_missing_does_not_exist.src";
    std::filesystem::remove(path);

    json req = {{"jsonrpc", "2.0"},
                {"id", 7},
                {"method", "textDocument/formatting"},
                {"params", {{"textDocument", {{"uri", trust::utils::filePathToUri(path)}}}, {"options", json::object()}}}};
    trust::lsp::formatting::handleFormatting(transport, documents, opts, req);

    const json resp = transport.lastResponse();
    ASSERT_FALSE(resp.is_discarded());
    EXPECT_EQ(resp.value("id", json()), 7);
    ASSERT_TRUE(resp.contains("error")) << resp.dump();
    EXPECT_EQ(resp["error"].value("code", 0), -32803);
}

TEST(LspFormattingTest, FormattableDocumentReturnsEdits) {
    MockLspTransport transport;
    LspOptions opts;
    trust::lsp::DocumentManager documents;
    const std::string path = "/tmp/trust_format_contract.src";
    {
        std::ofstream out(path);
        out << "x:=1;\n";
    }
    std::filesystem::remove("/tmp/.trust-format");

    json req = {{"jsonrpc", "2.0"},
                {"id", 8},
                {"method", "textDocument/formatting"},
                {"params", {{"textDocument", {{"uri", trust::utils::filePathToUri(path)}}}, {"options", json::object()}}}};
    trust::lsp::formatting::handleFormatting(transport, documents, opts, req);

    const json resp = transport.lastResponse();
    ASSERT_FALSE(resp.is_discarded());
    EXPECT_EQ(resp.value("id", json()), 8);
    EXPECT_FALSE(resp.contains("error")) << resp.dump();
    ASSERT_TRUE(resp.contains("result")) << resp.dump();
    EXPECT_TRUE(resp["result"].is_array());
    std::filesystem::remove(path);
}