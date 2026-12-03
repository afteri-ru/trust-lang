// test/unit/diag/error_report_test.cpp
// Единый путь эмиссии ошибки: числовой код и текст берутся из таблицы (TRUST_ERROR_SET);
// рассинхронизация формата — управляемый ICE (FAULT), а не необработанный std::format_error.
#include "test_diag_ids.hpp"

#include "diag/diag.hpp"
#include "diag/serialize/json_formatter.hpp"
#include "diag/serialize/sarif_formatter.hpp"
#include "session/context.hpp"
#include "utils/ice.hpp"
#include "utils/utils.hpp"

#include <gtest/gtest.h>

#include <sstream>
#include <string>

namespace trust {
namespace {

class ErrorReportFixture : public ::testing::Test {
  protected:
    void SetUp() override {
        m_stream.str("");
        m_ctx.diag().clear();
        m_prev_err = setErrs(&m_stream);
    }
    void TearDown() override { setErrs(m_prev_err); }

    std::ostream* m_prev_err = nullptr;
    std::stringstream m_stream;
    Context m_ctx;
};

TEST_F(ErrorReportFixture, AttachesNumericCodeAndTableMessage) {
    DiagnosticEntry* entry = m_ctx.diag().reportError(trust::diagtest::ErrorId::TestNumeric, MapperRange{}, 42);
    ASSERT_NE(entry, nullptr);
    EXPECT_EQ(entry->severity, Severity::Error);
    ASSERT_TRUE(entry->code.has_value());
    EXPECT_EQ(*entry->code, 99001u);
    EXPECT_EQ(entry->message, "test numeric error 42");
    EXPECT_TRUE(entry->optName.empty());
    EXPECT_EQ(m_ctx.diag().errorCount(), 1);
}

TEST_F(ErrorReportFixture, FormatMismatchRaisesIce) {
    EXPECT_THROW(m_ctx.diag().reportError(trust::diagtest::ErrorId::TestFormatMismatch, MapperRange{}, 42), trust::ice::InternalCompilerError);
}

// Класс идентичности определяется ОБЪЯВЛЕНИЕМ, а не эффективной severity: escalated warning
// остаётся cli-именем (числового кода у него нет).
TEST_F(ErrorReportFixture, EscalatedWarningKeepsCliIdentity) {
    m_ctx.diag().report(Severity::Error, MapperRange{}, trust::diagtest::DiagId::TestWarning, "escalated {}", 1);
    ASSERT_FALSE(m_ctx.diag().diagnostics().empty());
    const DiagnosticEntry& entry = m_ctx.diag().diagnostics().back();
    EXPECT_EQ(entry.severity, Severity::Error);
    EXPECT_FALSE(entry.code.has_value());
    EXPECT_EQ(entry.optName, "test-warning");
}

// Реальная запись reportError проецируется в структурированные форматы: JSON — число, SARIF — строка.
TEST_F(ErrorReportFixture, NumericCodeProjectsToStructuredFormats) {
    DiagnosticEntry* entry = m_ctx.diag().reportError(trust::diagtest::ErrorId::TestNumeric, MapperRange{}, 7);
    ASSERT_NE(entry, nullptr);

    std::ostringstream json;
    JsonFormatter jsonFormatter(json);
    jsonFormatter.write(*entry, &m_ctx);
    EXPECT_NE(json.str().find("\"code\": 99001"), std::string::npos) << json.str();

    std::ostringstream sarif;
    SarifFormatter sarifFormatter(ToolInfo{"TrustLang", "test"}, sarif);
    sarifFormatter.write(*entry, &m_ctx);
    EXPECT_NE(sarif.str().find("\"ruleId\": \"99001\""), std::string::npos) << sarif.str();
}

} // namespace
} // namespace trust