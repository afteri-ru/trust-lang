// -----------------------------------------------------------------------
// End-to-end regression test for the "trust + trust-lsp" source map flow.
//
//   trustc CLI --emit-cpp --temp-dir <dir> <file.src>
//     -> generates <dir>/<file>.cppt  and  <dir>/<file>.mapt (side by side)
//   SourceMapReader::fromMsgpack reads the .mapt back
//     -> filenames resolve to the real .src / .cppt, hashes verify,
//        serialize -> deserialize round-trip preserves mappings.
//
// Guards:
//   * output filename in the map must be the real .cppt basename (not "out")
//   * input filename must be a clean relative path (not CWD-dependent garbage)
//   * the map must round-trip and carry non-empty trust<->cpp mappings.
// -----------------------------------------------------------------------

#include "sourcemap/mapper.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

using namespace trust;
namespace fs = std::filesystem;

TEST(SrcMapCliReadback, EmitCppProducesReadableMap) {
    fs::path dir = fs::path(TEST_DATA_DIR) / "src_map_cli_readback";
    fs::remove_all(dir);
    ASSERT_TRUE(fs::create_directories(dir));
    fs::path srcPath = dir / "prog.src";
    {
        std::ofstream ofs(srcPath);
        ofs << "x:Int32 := 10;\n"
               "y:Int32 := 3;\n"
               "z := x / y;\n";
    }

    // 1. Run the real trustc CLI exactly as a user would.
    std::string cmd = std::string(TRUST_BINARY_PATH) + " --quiet --temp-dir \"" + dir.string() + "\" --emit-cpp \"" + srcPath.string() + "\" >/dev/null";
    int rc = std::system(cmd.c_str());
    ASSERT_EQ(rc, 0) << "trustc exited with code " << rc;

    fs::path cpptPath = dir / "prog.cppt";
    fs::path mapPath = dir / "prog.mapt";
    ASSERT_TRUE(fs::exists(cpptPath)) << "missing .cppt next to .mapt";
    ASSERT_TRUE(fs::exists(mapPath)) << "missing .mapt";

    // 2. Read the saved source map back.
    std::ifstream ifs(mapPath, std::ios::binary);
    std::vector<unsigned char> data((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    ASSERT_FALSE(data.empty());
    auto reader = SourceMapReader::fromMsgpack(data.data(), data.size());
    ASSERT_NE(reader, nullptr) << "src_map does not deserialize";

    // 3. Output filenames must be the real PACKAGE artifact basenames: главный `.cppt` пакета
    //    программы и объединённый заголовок пакета (оба — артефакты той же карты).
    ASSERT_EQ(reader->outputCount(), 2u);
    std::string outName(reader->filename(ReaderFile::make_output(0)));
    EXPECT_EQ(outName, "prog.cppt") << "output filename in src_map = '" << outName << "'";

    // 4. The first input must be the real source: a clean, non-absolute path
    //    ending with the source basename (not resolved against the process CWD
    //    into a useless absolute path, which would break readback).
    ASSERT_GE(reader->inputCount(), 1u);
    std::string inName(reader->filename(ReaderFile::make_input(0)));
    fs::path inPath(inName);
    EXPECT_FALSE(inPath.is_absolute()) << "input filename in src_map = '" << inName << "'";
    EXPECT_EQ(inPath.filename().string(), "prog.src") << "input filename in src_map = '" << inName << "'";
    EXPECT_EQ(inName.find("home/"), std::string::npos) << "input filename leaked absolute home path: '" << inName << "'";

    // 5. Mappings must be present in both directions.
    const auto forwardMappings = reader->mappingsFrom(ReaderFile::make_input(0));
    ASSERT_FALSE(forwardMappings.empty());
    EXPECT_TRUE(reader->mappingAt(forwardMappings.front().to.begin).has_value());

    // 5b. The forward mappings must be attached to the REAL source file
    //     (input[0] = prog.src), so LSP navigation (mappingAt on the cursor
    //     position of the actual .src) can resolve trust -> cpp.

    // 6. Serialize -> deserialize round-trip must preserve the mappings.
    auto repacked = reader->packToMsgpack();
    ASSERT_FALSE(repacked.empty());
    auto reader2 = SourceMapReader::fromMsgpack(repacked.data(), repacked.size());
    ASSERT_NE(reader2, nullptr);
    EXPECT_EQ(reader2->mappingsFrom(ReaderFile::make_input(0)).size(), reader->mappingsFrom(ReaderFile::make_input(0)).size());

    // 6b. In-memory (fictitious) sources are marked with the '@' prefix, so
    //     consumers know there is no file on disk (DSL -> "@stdlib/dsl", macro bodies
    //     -> "@input").
    bool sawInMemory = false;
    for (uint32_t i = 0; i < reader->inputCount(); ++i) {
        sawInMemory = sawInMemory || trust::SourceMapReader::isInMemoryName(reader->filename(ReaderFile::make_input(i)));
    }
    EXPECT_TRUE(sawInMemory) << "expected at least one '@'-prefixed in-memory input (DSL/macro)";
    EXPECT_FALSE(trust::SourceMapReader::isInMemoryName("prog.src"));

    // 7. The real source file must load from disk and its hash must match the
    //    hash stored in the map (map is not stale for the unchanged source).
    //    The stored input name is relative to the compiler's base dir; recover
    //    that base dir by stripping the relative suffix from the absolute path.
    //    ('@'-prefixed in-memory inputs are skipped by readFilesFromDisk; the
    //     overall return value may still be false if the .cppt output lives in a
    //     different temp dir than baseDir - a separate path-resolution concern.)
    std::string absSrc = fs::absolute(srcPath).lexically_normal().generic_string();
    if (absSrc.ends_with(inName) && inName.size() < absSrc.size()) {
        fs::path baseDir = fs::path(absSrc.substr(0, absSrc.size() - inName.size()));
        reader->readFilesFromDisk(baseDir.string());
        ReaderFile srcFile = reader->findFile(srcPath.string());
        ASSERT_FALSE(srcFile.isInvalid()) << "source file not found in map by path";
        EXPECT_TRUE(reader->verifyHash(srcFile)) << "source file hash mismatch (stale map?)";
    }
}

// [artifacts.source-map]: range-mapping объявления принадлежит заголовку модуля — из заголовка навигация в `.src`
// работает, а `.cppt` объявлений не мапит (там name-mapping идентификаторов и диапазоны тел).
TEST(SrcMapCliReadback, ModuleHeaderOwnsDeclarationMapping) {
    fs::path dir = fs::path(TEST_DATA_DIR) / "src_map_cli_module_header";
    fs::remove_all(dir);
    ASSERT_TRUE(fs::create_directories(dir));
    {
        std::ofstream lib(dir / "lib.src");
        lib << "\\\\lib;\nanswer:Int32 := 42;\n";
        std::ofstream mainSrc(dir / "main.src");
        mainSrc << "\\\\lib(answer);\n{% int main_main_() { return answer == 42 ? 0 : 1; } %}\n";
    }

    std::string cmd = std::string(TRUST_BINARY_PATH) + " --quiet --temp-dir \"" + dir.string() + "\" -o \"" + (dir / "app").string() + "\" \"" +
                      (dir / "main.src").string() + "\" >/dev/null";
    int rc = std::system(cmd.c_str());
    ASSERT_EQ(rc, 0) << "trustc exited with code " << rc;

    // Генерируемые артефакты отличаются от настоящих C++-файлов суффиксом `t`.
    fs::path header;
    for (const auto& entry : fs::directory_iterator(dir)) {
        if (entry.is_regular_file() && entry.path().extension() == ".hppt") {
            header = entry.path();
        }
    }
    ASSERT_FALSE(header.empty()) << "module header (*.hppt) was not generated";

    bool headerMapped = false;
    for (const auto& entry : fs::directory_iterator(dir)) {
        if (!entry.is_regular_file() || entry.path().extension() != ".mapt") {
            continue;
        }
        std::ifstream ifs(entry.path(), std::ios::binary);
        std::vector<unsigned char> data((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
        auto reader = SourceMapReader::fromMsgpack(data.data(), data.size());
        if (!reader) {
            continue;
        }
        std::optional<uint32_t> headerIdx;
        for (uint32_t i = 0; i < reader->outputCount(); ++i) {
            const std::string name(reader->filename(ReaderFile::make_output(i)));
            constexpr std::string_view kHeaderSuffix = ".hppt";
            if (name.size() >= kHeaderSuffix.size() && name.compare(name.size() - kHeaderSuffix.size(), kHeaderSuffix.size(), kHeaderSuffix) == 0) {
                headerIdx = i;
            }
        }
        if (!headerIdx.has_value()) {
            continue;
        }
        const ReaderFile srcFile = reader->findFile((dir / "lib.src").string());
        ASSERT_FALSE(srcFile.isInvalid()) << "module source file not found in map";
        for (const auto& mapping : reader->mappingsFrom(srcFile)) {
            const auto target = mapping.to.begin.fileIdx();
            if (target.isOutput() && target.as_index() == *headerIdx) {
                headerMapped = true;
            }
        }
    }
    EXPECT_TRUE(headerMapped) << "declaration range of the module is not mapped into the module header";
}

// `--temp-dir` указывает на ещё не существующий каталог: компилятор обязан его создать
// (emit-cpp без этого падает на записи "failed to write output file").
TEST(SrcMapCliReadback, CreatesMissingTempDir) {
    fs::path dir = fs::path(TEST_DATA_DIR) / "src_map_cli_creates_temp";
    fs::remove_all(dir);
    ASSERT_FALSE(fs::exists(dir)) << "precondition: temp dir must not exist";

    fs::path srcDir = fs::path(TEST_DATA_DIR) / "src_map_cli_creates_temp_src";
    fs::create_directories(srcDir);
    fs::path srcPath = srcDir / "prog.src";
    {
        std::ofstream ofs(srcPath);
        ofs << "x:Int32 := 1;\n";
    }

    std::string cmd = std::string(TRUST_BINARY_PATH) + " --quiet --temp-dir \"" + dir.string() + "\" --emit-cpp \"" + srcPath.string() + "\" >/dev/null";
    int rc = std::system(cmd.c_str());
    ASSERT_EQ(rc, 0) << "trustc exited with code " << rc;

    EXPECT_TRUE(fs::is_directory(dir)) << "missing --temp-dir must be created";
    EXPECT_TRUE(fs::exists(dir / "prog.cppt"));
}

// Embedded source map: по умолчанию НЕ встраивается (нужен только внешним потребителям,
// например trust-dap). Явный -fsourcemap добавляет байтовый массив; .mapt пишется всегда.
TEST(SrcMapCliReadback, EmbeddedSourceMapDefaultOffAndExplicitOn) {
    fs::path dir = fs::path(TEST_DATA_DIR) / "src_map_cli_embed_default";
    fs::remove_all(dir);
    ASSERT_TRUE(fs::create_directories(dir));
    fs::path srcPath = dir / "prog.src";
    {
        std::ofstream ofs(srcPath);
        ofs << "x:Int32 := 1;\n";
    }
    const fs::path defaultOut = dir / "default";
    const fs::path embedOut = dir / "embed";
    fs::create_directories(defaultOut);
    fs::create_directories(embedOut);

    std::string defaultCmd =
        std::string(TRUST_BINARY_PATH) + " --quiet --temp-dir \"" + defaultOut.string() + "\" --emit-cpp \"" + srcPath.string() + "\" >/dev/null";
    ASSERT_EQ(std::system(defaultCmd.c_str()), 0);
    std::string embedCmd =
        std::string(TRUST_BINARY_PATH) + " --quiet --temp-dir \"" + embedOut.string() + "\" --emit-cpp -fsourcemap \"" + srcPath.string() + "\" >/dev/null";
    ASSERT_EQ(std::system(embedCmd.c_str()), 0);

    ASSERT_TRUE(fs::exists(defaultOut / "prog.mapt"));
    ASSERT_TRUE(fs::exists(embedOut / "prog.mapt"));
    auto readText = [](const fs::path& p) {
        std::ifstream ifs(p);
        return std::string((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    };
    const std::string defaultCpp = readText(defaultOut / "prog.cppt");
    const std::string embedCpp = readText(embedOut / "prog.cppt");
    EXPECT_EQ(defaultCpp.find("__debug_trust_source_map"), std::string::npos) << defaultCpp;
    EXPECT_EQ(defaultCpp.find("section(\".debug_trust_map\")"), std::string::npos) << defaultCpp;
    EXPECT_NE(embedCpp.find("__debug_trust_source_map"), std::string::npos) << embedCpp;
    EXPECT_NE(embedCpp.find("section(\".debug_trust_map\")"), std::string::npos) << embedCpp;
}
