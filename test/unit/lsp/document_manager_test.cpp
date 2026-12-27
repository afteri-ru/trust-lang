// Unit-тесты владельца LSP-кэшей: сервисное состояние `DocumentManager` и границы
// `AnalysisService` (вне полного сервера — только документ-операции и публикация).
#include "lsp/trust_lsp_test_fixture.hpp"

#include "lsp/services/analysis_service.hpp"
#include "lsp/services/document_manager.hpp"

#include <chrono>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace {

json openRequest(const std::string& path, const std::string& text) {
    return {{"jsonrpc", "2.0"},
            {"method", "textDocument/didOpen"},
            {"params", {{"textDocument", {{"uri", trust::utils::filePathToUri(path)}, {"languageId", "trust"}, {"version", 1}, {"text", text}}}}}};
}

json changeRequest(const std::string& path) {
    return {{"jsonrpc", "2.0"},
            {"method", "textDocument/didChange"},
            {"params", {{"textDocument", {{"uri", trust::utils::filePathToUri(path)}, {"version", 2}}}, {"contentChanges", json::array()}}}};
}

} // namespace

namespace {

/// Запись путей пере-транспиляции в порядке вызова (вместо лямбды-замыкания).
struct TranspileRecorder {
    std::vector<std::string>* paths;

    std::optional<std::string> operator()(const std::string& path, const std::string&) const {
        paths->push_back(path);
        return std::nullopt;
    }
};

/// Обратные вызовы публикации/лога в этом тесте не наблюдаются.
struct IgnorePath {
    void operator()(const std::string&) const {}
};

} // namespace

// [determinism.reproducibility]: порядок отложенных пере-транспиляций не зависит от обхода unordered-контейнера —
// пути обрабатываются детерминированно (по возрастанию), повторный цикл даёт тот же порядок.
TEST(DocumentManagerTest, FlushPendingTranspileOrdersDocumentsDeterministically) {
    trust::lsp::DocumentManager documents;
    std::vector<std::string> transpiled;
    documents.setCallbacks(TranspileRecorder{&transpiled}, IgnorePath{}, IgnorePath{});

    const std::string first = "/tmp/dm_order_1.src";
    const std::string second = "/tmp/dm_order_2.src";
    documents.didOpen(openRequest(second, "y := 2;\n"));
    documents.didOpen(openRequest(first, "x := 1;\n"));
    ASSERT_EQ(transpiled.size(), 2U);

    documents.didChange(changeRequest(second));
    documents.didChange(changeRequest(first));
    std::this_thread::sleep_for(std::chrono::milliseconds(trust::lsp::DocumentManager::kDebounceMs + 50));
    transpiled.clear();
    documents.flushPendingTranspile();
    ASSERT_EQ(transpiled.size(), 2U) << "both pending documents must be re-transpiled";
    EXPECT_EQ(transpiled[0], first) << "flush order must be deterministic (ascending path)";
    EXPECT_EQ(transpiled[1], second);
}

// Граница владельца: запись кэша без прогона — нарушение инварианта (ICE), а не «нет диагностик»
// (EXPECT в publishDiagnostics вместо разыменования nullptr).
TEST(AnalysisServiceTest, PublishDiagnosticsWithoutCompilationRunIsIce) {
    MockLspTransport transport;
    LspOptions opts;
    trust::lsp::DocumentManager documents;
    trust::lsp::CachedSource cached;
    cached.sourceMap = nullptr;
    const std::string path = "/tmp/dm_no_run.src";
    documents.putSource(path, std::move(cached));

    trust::lsp::AnalysisService service(transport, opts, documents);
    EXPECT_THROW(service.publishDiagnostics(trust::utils::filePathToUri(path)), std::exception);
}