// Позиции LSP: единый кодек UTF-16 ↔ байты (utils/strings/strings_utf8.hpp) и его применение
// к LSP-семантике: positionToOffset / fullDocumentUtf16Range, инкрементальная синхронизация.
#include "lsp/catalog/lsp_utils.hpp"
#include "lsp/services/document_manager.hpp"
#include "utils/strings/strings_utf8.hpp"

#include <gtest/gtest.h>

#include <nlohmann/json.hpp>

#include <filesystem>
#include <fstream>
#include <string>

using json = nlohmann::json;
namespace fs = std::filesystem;

namespace {

// ─── Кодек UTF-16 ↔ UTF-8 ───

TEST(LspPosition, Utf16ByteOffsetsRoundTripCyrillic) {
    const std::string line = "привет := 1;";
    // «привет» — 6 code points, 12 байт UTF-8.
    EXPECT_EQ(trust::utils::utf16ToByteOffset(line, 0), 0);
    EXPECT_EQ(trust::utils::utf16ToByteOffset(line, 6), 12);
    EXPECT_EQ(trust::utils::utf16ToByteOffset(line, 7), 13); // пробел после имени
    EXPECT_EQ(trust::utils::byteOffsetToUtf16(line, 12), 6);
    EXPECT_EQ(trust::utils::byteOffsetToUtf16(line, 0), 0);
}

TEST(LspPosition, AstralCodePointIsSurrogatePairInUtf16) {
    const std::string line = "a\xF0\x9F\x98\x80"
                             "b"; // a😀b
    EXPECT_EQ(trust::utils::utf16ToByteOffset(line, 1), 1);
    EXPECT_EQ(trust::utils::utf16ToByteOffset(line, 3), 5); // паре принадлежат ДВЕ единицы
    EXPECT_EQ(trust::utils::utf16ToByteOffset(line, 2), 1); // позиция внутри пары → начало code point
    EXPECT_EQ(trust::utils::byteOffsetToUtf16(line, 5), 3);
}

// ─── LSP Position → байтовый offset ───

TEST(LspPosition, PositionToOffsetIsLineRelativeUtf16) {
    const std::string text = "имя := 1;\nвтор := 2;\n";
    // Строка 0: "имя" = 6 байт, 3 UTF-16 units.
    EXPECT_EQ(trust::lsp::positionToOffset(text, 0, 3), 6);
    // Строка 1 начинается с байта 13 (12 байт + '\n'): "втор" = 8 байт.
    EXPECT_EQ(trust::lsp::positionToOffset(text, 1, 0), 13);
    EXPECT_EQ(trust::lsp::positionToOffset(text, 1, 4), 21);
    EXPECT_EQ(trust::lsp::positionToOffset(text, 1, 3), 19);
}

TEST(LspPosition, FullDocumentRangeCountsUtf16UnitsInLastLine) {
    const json range = trust::lsp::fullDocumentUtf16Range("x := 1;\n# ком");
    EXPECT_EQ(range["start"]["line"], 0);
    EXPECT_EQ(range["start"]["character"], 0);
    EXPECT_EQ(range["end"]["line"], 1);
    // "# ком" — 5 code points (не 7 байт).
    EXPECT_EQ(range["end"]["character"], 5);
}

// ─── Инкрементальная синхронизация документа ───

class LspDocumentSyncTest : public ::testing::Test {
  protected:
    void SetUp() override {
        dir_ = fs::temp_directory_path() / "trust_lsp_position_test";
        fs::remove_all(dir_);
        ASSERT_TRUE(fs::create_directories(dir_));
        path_ = (dir_ / "sync.src").string();
    }

    void TearDown() override { fs::remove_all(dir_); }

    trust::lsp::DocumentManager documents_;
    fs::path dir_;
    std::string path_;
};

TEST_F(LspDocumentSyncTest, IncrementalEditInsideCyrillicKeepsSourceIntact) {
    std::ofstream(path_) << "имя := \"мир\";\n";
    // Замена «имя» (UTF-16 units 0..3) на «x»: старая байтовая логика резала внутри 'м'.
    const json changes = json::array({{{"range", {{"start", {{"line", 0}, {"character", 0}}}, {"end", {{"line", 0}, {"character", 3}}}}}, {"text", "x"}}});
    EXPECT_EQ(documents_.applyContentChanges(path_, changes), "x := \"мир\";\n");
}

TEST_F(LspDocumentSyncTest, IncrementalInsertAfterCyrillicLandsOnUtf16Boundary) {
    std::ofstream(path_) << "имя := 1;\n";
    // Вставка после «имя := » (7 UTF-16 units) перед '1'.
    const json changes = json::array({{{"range", {{"start", {{"line", 0}, {"character", 7}}}, {"end", {{"line", 0}, {"character", 7}}}}}, {"text", "42 + "}}});
    EXPECT_EQ(documents_.applyContentChanges(path_, changes), "имя := 42 + 1;\n");
}

} // namespace