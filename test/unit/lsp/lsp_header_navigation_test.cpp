#include "lsp/trust_lsp_test_fixture.hpp"

// Заголовок модуля, исчезнувшего из новой компиляции, не остаётся адресуемым: обратный маппинг
// снимается при ре-анализе (иначе навигация вела бы в артефакт прежнего прогона).
TEST_F(TrustLspTest, StaleHeaderMappingIsDroppedAfterReanalysis) {
    const std::string libPath = tmpDir + "/lib.src";
    const std::string mainPath = tmpDir + "/main.src";
    std::ofstream(libPath) << "\\\\lib {\n    :Point ::= :Struct{ x:Int32 := _; };\n};\n";
    std::ofstream(mainPath) << "\\\\lib(Point);\n@main():Int32 := { @return 0; };\n";

    json openReq = {
        {"jsonrpc", "2.0"},
        {"method", "textDocument/didOpen"},
        {"params",
         {{"textDocument",
           {{"uri", "file://" + mainPath}, {"languageId", "trust"}, {"version", 1}, {"text", "\\\\lib(Point);\n@main():Int32 := { @return 0; };\n"}}}}}};
    lsp->handleNotification(openReq);
    transport.capturedOutput.clear();

    const std::string headerPath = testCppDir + "/main.hppt";
    ASSERT_TRUE(fs::exists(headerPath)) << "program package header artifact must be generated";

    // Импорт убран: модуль больше не входит в компиляцию, его заголовок перестаёт быть адресуемым.
    json changeReq = {
        {"jsonrpc", "2.0"},
        {"method", "textDocument/didChange"},
        {"params",
         {{"textDocument", {{"uri", "file://" + mainPath}, {"version", 2}}}, {"contentChanges", {{{"text", "@main():Int32 := { @return 1; };\n"}}}}}}};
    lsp->handleNotification(changeReq);

    json defReq = {{"jsonrpc", "2.0"},
                   {"id", 101},
                   {"method", "textDocument/definition"},
                   {"params", {{"textDocument", {{"uri", "file://" + headerPath}}}, {"position", {{"line", 0}, {"character", 0}}}}}};
    lsp->handleRequest(defReq);

    json resp = transport.lastResponse();
    ASSERT_FALSE(resp.is_discarded());
    EXPECT_TRUE(resp["result"].is_null()) << resp.dump();
}

// [artifacts.source-map]: заголовок модуля `<enc>.hppt` — артефакт общей карты исходников; навигация ИЗ ЗАГОЛОВКА
// в `.src` владельца обязана работать (это LSP-кейс требования, а не только наличие файла).
TEST_F(TrustLspTest, DefinitionFromModuleHeaderResolvesInModuleSource) {
    const std::string libPath = tmpDir + "/lib.src";
    const std::string mainPath = tmpDir + "/main.src";
    std::ofstream(libPath) << "\\\\lib {\n    :Point ::= :Struct{ x:Int32 := _; };\n};\n";
    std::ofstream(mainPath) << "\\\\lib(Point);\n@main():Int32 := { @return 0; };\n";

    const std::string mainText = "\\\\lib(Point);\n@main():Int32 := { @return 0; };\n";
    json openReq = {{"jsonrpc", "2.0"},
                    {"method", "textDocument/didOpen"},
                    {"params", {{"textDocument", {{"uri", "file://" + mainPath}, {"languageId", "trust"}, {"version", 1}, {"text", mainText}}}}}};
    lsp->handleNotification(openReq);
    transport.capturedOutput.clear();

    const std::string headerPath = testCppDir + "/main.hppt";
    ASSERT_TRUE(fs::exists(headerPath)) << "program package header artifact must be generated";

    // Позиция объявления типа внутри заголовка (имя `Point`).
    std::ifstream header(headerPath);
    std::string line;
    int lineNo = -1;
    int column = -1;
    for (int lineIndex = 0; std::getline(header, line); ++lineIndex) {
        const std::size_t pos = line.find("Point");
        if (pos != std::string::npos) {
            lineNo = lineIndex;
            column = static_cast<int>(pos);
            break;
        }
    }
    ASSERT_GE(lineNo, 0) << "type declaration must be published in the module header";

    json defReq = {{"jsonrpc", "2.0"},
                   {"id", 100},
                   {"method", "textDocument/definition"},
                   {"params", {{"textDocument", {{"uri", "file://" + headerPath}}}, {"position", {{"line", lineNo}, {"character", column}}}}}};
    lsp->handleRequest(defReq);

    json resp = transport.lastResponse();
    ASSERT_FALSE(resp.is_discarded());
    ASSERT_TRUE(resp.contains("result") && resp["result"].is_object()) << resp.dump();
    const std::string targetUri = resp["result"]["uri"].get<std::string>();
    EXPECT_NE(targetUri.find("lib.src"), std::string::npos) << targetUri;
}