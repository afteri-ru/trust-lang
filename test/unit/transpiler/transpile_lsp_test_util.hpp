#ifndef TRANSPILE_LSP_TEST_UTIL_HPP
#define TRANSPILE_LSP_TEST_UTIL_HPP
// Shared helpers for transpiler pipeline + source map tests
// (transpile_lsp_test.cpp / transpile_lsp_mapping_test.cpp).
#include "session/context.hpp"
#include "types/type_system.hpp"
#include "target/target.hpp"
#include "ast/term_to_ast.hpp"
#include "semantic/core/pass_runner.hpp"
#include "ir/hir_module.hpp"
#include "syntax/parser.h"
#include "syntax/term/term.h"
#include "transpiler/transpiler.hpp"
#include "support/codegen_services_test_util.hpp"
#include "pipeline/pipeline.hpp"
#include "pipeline/sourcemap/source_map.hpp"
#include "sourcemap/mapper.hpp"
#include "syntax/macro.h"
#include "support/cpp_facts_test_util.hpp"
#include "support/test_decl_ids.hpp"
#include "transpiler/builtin_string_impl_test_util.hpp"
#include "transpiler/builtin_rational_impl_test_util.hpp"
#include "transpiler/builtin_dict_impl_test_util.hpp"
#include "transpiler/builtin_container_impl_test_util.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace trust {

// Helper: transpile test source directly (Parser -> AST -> semantic -> C++), returns output idx
// Note: Parser::ParseText registers the text under the given source name
// (see Parser::ParseText: m_ctx.source().addSource(sourceName, text)).
inline void transpileForTest(TypeSystem& registry, Context& ctx, std::string_view trustCode, MapperFile* outCppIdx = nullptr) {
    // Реализация StrChar/StrWChar (в реальной сборке — из stdlib/builtin/string.src); юнит-тесты
    // транслируют без prelude, поэтому сеют ту же реализацию напрямую.
    test::seedIntrinsicCppFacts(ctx.target(), ctx.readTypes());
    seedStringRuntimeImpl(ctx);
    seedRationalRuntimeImpl(ctx);
    seedDictRuntimeImpl(ctx);
    seedArrayRuntimeImpl(ctx);
    seedRangeRuntimeImpl(ctx);
    // 1. Parse with legacy parser (registers "input" source file)
    trust::Parser parser(ctx);
    trust::TermPtr term = parser.ParseText(trustCode);
    ASSERT_NE(term, nullptr);

    // 2. Convert Term tree to AST nodes
    auto ast_nodes = TermToAstConverter::termToAst(term, ctx);
    ASSERT_FALSE(ast_nodes.empty());

    // 3. Semantic analysis
    SemanticPassRunner runner(ctx, registry);
    test::ensureTestDeclarationIds(ast_nodes, "\\unit-transpile");
    runner.run(ast_nodes);

    // 4. HIR: производная форма (клон AST + lowering) — структурный вход кодогенерации.
    //    Исходная AST остаётся неизменённой. Семантика могла сбросить TypeSystem (reset() чистит
    //    per-instance определения BuiltinRegistry), поэтому перед HIR реализацию пере-сеем.
    seedStringRuntimeImpl(ctx);
    seedRationalRuntimeImpl(ctx);
    seedDictRuntimeImpl(ctx);
    seedArrayRuntimeImpl(ctx);
    seedRangeRuntimeImpl(ctx);
    HirModule hir = buildHir(ast_nodes, ctx, registry);

    // 5. Generate C++
    MapperFile cppIdx = ctx.source().addOutput("test.cpp", true);
    ASSERT_FALSE(cppIdx.isInvalid());
    CppTranspiler transpiler(codegenServices(ctx));
    transpiler.generateToFile(hir, cppIdx);

    if (outCppIdx) {
        *outCppIdx = cppIdx;
    }
}

// -- Хелперы для проверки записи .cppt/.mapt на диск --

// Сохраняет транспилированный C++ + source map в _build/test_data/<testName>/
// (путь по имени юнит-теста, временные имена не используются).
// Проверяет создание .cppt и .mapt на диске и что .mapt читается
// через SourceMapReader::fromMsgpack и содержит range-маппинги.
inline void saveAndCheckDisk(Context& ctx, MapperFile cppIdx, const std::string& testName) {
    namespace fs = std::filesystem;
    fs::path dir = fs::path(TEST_DATA_DIR) / testName;
    fs::remove_all(dir);
    ASSERT_TRUE(fs::create_directories(dir));

    fs::path cpptPath = dir / (testName + ".cppt");
    ASSERT_TRUE(trust::saveCppAndEmbedSourceMap(ctx.runServices(), cppIdx, cpptPath, /*verbose=*/false, /*program_record=*/{}, /*embed_source_map=*/true));

    ASSERT_TRUE(fs::exists(cpptPath)) << "missing .cppt: " << cpptPath;
    fs::path mapPath = cpptPath;
    mapPath.replace_extension(".mapt");
    ASSERT_TRUE(fs::exists(mapPath)) << "missing .mapt: " << mapPath;

    // .cppt содержит сгенерированный код и встроенную карту (байтовый массив в ELF-секции).
    // Директива `#embed` запрещена: артефакт обязан собираться любым компилятором C++23 ([target.executability]).
    std::ifstream cppIfs(cpptPath);
    std::string cpp((std::istreambuf_iterator<char>(cppIfs)), std::istreambuf_iterator<char>());
    EXPECT_FALSE(cpp.empty());
    EXPECT_EQ(cpp.find("#embed"), std::string::npos) << cpp;
    EXPECT_NE(cpp.find("__debug_trust_source_map"), std::string::npos) << cpp;
    EXPECT_NE(cpp.find("section(\".debug_trust_map\")"), std::string::npos) << cpp;

    // .mapt валиден и содержит range-маппинги (mapStart/mapStop).
    // Макро-раскрытие может регистрировать несколько одноимённых источников
    // "input", поэтому считаем маппинги по всем входным файлам.
    std::ifstream mapIfs(mapPath, std::ios::binary);
    std::vector<unsigned char> data((std::istreambuf_iterator<char>(mapIfs)), std::istreambuf_iterator<char>());
    ASSERT_FALSE(data.empty());
    auto reader = SourceMapReader::fromMsgpack(data.data(), data.size());
    ASSERT_NE(reader, nullptr);
    size_t mappingCount = 0;
    for (uint32_t i = 0; i < reader->inputCount(); ++i) {
        mappingCount += reader->mappingsFrom(ReaderFile::make_input(i)).size();
    }
    EXPECT_GE(mappingCount, 1u);
}

// 0-based индекс в строке → 1-based offset (используется makeLoc/textOf)
inline uint32_t off1(size_t idx0) {
    return static_cast<uint32_t>(idx0 + 1);
}

// Ищет input-файл с заданным содержимым. Parser::ParseText при раскрытии макросов
// регистрирует множество одноимённых источников "input", поэтому пользовательский
// код находится по содержимому, а не по индексу.
inline bool findInputBySource(const SourceMapReader* reader, std::string_view src, uint32_t& outIdx) {
    for (uint32_t i = 0; i < reader->inputCount(); ++i) {
        if (reader->source(ReaderFile::make_input(i)) == src) {
            outIdx = i;
            return true;
        }
    }
    return false;
}

} // namespace trust

#endif // TRANSPILE_LSP_TEST_UTIL_HPP
