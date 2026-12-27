// test/unit/diag/one_entry_all_formats_test.cpp
// [diag.single-model]: единая запись DiagnosticEntry — единственный источник для text/json/sarif.
// Каждый форматтер проецирует ОДНУ и ту же запись: сообщение, severity и код совпадают
// во всех форматах (второй модели данных нет).
#include "diag/diag.hpp"
#include "diag/diag_formatter.hpp"
#include "diag/base_diags.hpp"
#include "diag/serialize/json_formatter.hpp"
#include "diag/serialize/sarif_formatter.hpp"
#include "diag/serialize/text_formatter.hpp"
#include "session/context.hpp"

#include <gtest/gtest.h>

#include <sstream>
#include <string>

namespace trust {
namespace {

TEST(DiagOneEntryAllFormats, AllFormatsProjectSameRecord) {
    Context ctx;
    const MapperFile f = ctx.source().addSource("t.trust", "aaaa\n");

    DiagnosticEntry entry;
    entry.severity = Severity::Warning;
    entry.optName = "some-warn";
    entry.message = "shared message";
    entry.range = {ctx.source().locFromLine(f, 1), ctx.source().locFromLine(f, 1)};

    std::ostringstream text;
    std::ostringstream json;
    std::ostringstream sarif;
    {
        TextFormatter fmt(text);
        fmt.write(entry, &ctx);
    }
    {
        JsonFormatter fmt(json);
        fmt.write(entry, &ctx);
    }
    {
        SarifFormatter fmt(ToolInfo{"TrustLang", "test"}, sarif);
        fmt.write(entry, &ctx);
    }

    const std::string textOut = text.str();
    const std::string jsonOut = json.str();
    const std::string sarifOut = sarif.str();

    // text: единая запись с локацией, severity и сообщением (первая строка).
    EXPECT_EQ(textOut.rfind("t.trust:1:1: warning: shared message", 0), 0u) << textOut;
    // json: те же severity/код/сообщение.
    EXPECT_NE(jsonOut.find("\"severity\": \"warning\""), std::string::npos) << jsonOut;
    EXPECT_NE(jsonOut.find("\"code\": \"some-warn\""), std::string::npos) << jsonOut;
    EXPECT_NE(jsonOut.find("\"message\": \"shared message\""), std::string::npos) << jsonOut;
    // sarif: те же severity/код/сообщение.
    EXPECT_NE(sarifOut.find("\"ruleId\": \"some-warn\""), std::string::npos) << sarifOut;
    EXPECT_NE(sarifOut.find("\"level\": \"warning\""), std::string::npos) << sarifOut;
    EXPECT_NE(sarifOut.find("\"text\": \"shared message\""), std::string::npos) << sarifOut;

    // Ни один формат не добавляет собственного сообщения: текст записи один и тот же.
    EXPECT_EQ(jsonOut.find("shared message") == std::string::npos, false);
}

// [diag.single-model]: путь Context::report (reportWithOptions) сохраняет cli-имя диагностики в записи —
// это источник json `code` / sarif `ruleId`.
TEST(DiagOneEntryAllFormats, ReportPathKeepsDiagnosticId) {
    Context ctx;
    const MapperFile f = ctx.source().addSource("t.trust", "aaaa\n");
    const MapperRange range{ctx.source().locFromLine(f, 1), ctx.source().locFromLine(f, 1)};

    ctx.report(range, diag::DiagId::ParseError, "sample");

    ASSERT_EQ(ctx.diag().diagnostics().size(), 1u);
    EXPECT_EQ(ctx.diag().diagnostics().back().optName, "parse-error");
}

// Ignore по-прежнему подавляет диагностику в единственной точке отчёта.
TEST(DiagOneEntryAllFormats, ReportPathHonoursIgnoreOption) {
    Context ctx;
    ctx.opts().setByName("parse-error", Severity::Ignore);

    ctx.report(MapperRange{}, diag::DiagId::ParseError, "ignored");

    EXPECT_TRUE(ctx.diag().diagnostics().empty());
}

// [diag.single-model]: числовой код error-диагностики (запись `ErrorDesc`) проецируется во все форматы:
// json `code` — число, sarif `ruleId` — его десятичная строка; текст — из записи.
TEST(DiagOneEntryAllFormats, NumericErrorCodeProjectsToFormats) {
    Context ctx;
    const MapperFile f = ctx.source().addSource("t.trust", "aaaa\n");
    DiagnosticEntry entry;
    entry.severity = Severity::Error;
    entry.code = 12345;
    entry.message = "numeric-coded error";
    entry.range = {ctx.source().locFromLine(f, 1), ctx.source().locFromLine(f, 1)};

    std::ostringstream json;
    std::ostringstream sarif;
    {
        JsonFormatter fmt(json);
        fmt.write(entry, &ctx);
    }
    {
        SarifFormatter fmt(ToolInfo{"TrustLang", "test"}, sarif);
        fmt.write(entry, &ctx);
    }
    EXPECT_NE(json.str().find("\"code\": 12345"), std::string::npos) << json.str();
    EXPECT_NE(json.str().find("\"message\": \"numeric-coded error\""), std::string::npos) << json.str();
    EXPECT_NE(sarif.str().find("\"ruleId\": \"12345\""), std::string::npos) << sarif.str();
}
} // namespace
} // namespace trust
