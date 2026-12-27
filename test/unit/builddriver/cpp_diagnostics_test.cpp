#include "builddriver/build/cpp_diagnostics.hpp"

#include <gtest/gtest.h>

#include <string>

using namespace trust;

// ═══════════════════════════════════════════════════════════════
//  parseCppDiagnosticsJson — разбор JSON-вывода компилятора (P3-3)
// ═══════════════════════════════════════════════════════════════

TEST(CppDiagnostics, ParsesJsonErrorWithLocation) {
    const std::string out = R"([{"kind": "error",
        "message": "no matching constructor for 'Shared<Node>'",
        "option": "-fpermissive",
        "locations": [{"caret": {"file": "/tmp/build/prog.cppt", "line": 12, "column": 34, "byte-column": 34}}]}])";
    const auto diags = parseCppDiagnosticsJson(out);
    ASSERT_EQ(diags.size(), 1u);
    EXPECT_EQ(diags[0].file, "/tmp/build/prog.cppt");
    EXPECT_EQ(diags[0].line, 12u);
    EXPECT_EQ(diags[0].column, 34u);
    EXPECT_EQ(diags[0].severity, Severity::Error);
    EXPECT_EQ(diags[0].message, "no matching constructor for 'Shared<Node>'");
    EXPECT_EQ(diags[0].option, "-fpermissive");
}

TEST(CppDiagnostics, ParsesJsonErrorAndNote) {
    const std::string out = R"([{"kind": "error", "message": "invalid conversion",
        "locations": [{"caret": {"file": "src/prog.cppt", "line": 7, "byte-column": 5}}]},
        {"kind": "note", "message": "in instantiation of template",
        "locations": [{"caret": {"file": "src/prog.cppt", "line": 9, "byte-column": 1}}]}])";
    const auto diags = parseCppDiagnosticsJson(out);
    ASSERT_EQ(diags.size(), 2u);
    EXPECT_EQ(diags[0].severity, Severity::Error);
    EXPECT_EQ(diags[1].severity, Severity::Note);
    EXPECT_EQ(diags[1].line, 9u);
}

TEST(CppDiagnostics, SkipsNonJsonNoiseAroundArray) {
    const std::string out = "make[1]: Entering directory '/tmp/build'\n"
                            R"([{"kind": "warning", "message": "unused variable",
        "locations": [{"caret": {"file": "b.cpp", "line": 2, "byte-column": 3}}]}])"
                            "\nmake: *** [Makefile:12: executable] Error 1\n";
    const auto diags = parseCppDiagnosticsJson(out);
    ASSERT_EQ(diags.size(), 1u);
    EXPECT_EQ(diags[0].severity, Severity::Warning);
    EXPECT_EQ(diags[0].file, "b.cpp");
    EXPECT_EQ(diags[0].column, 3u);
}

TEST(CppDiagnostics, ParsesNestedChildren) {
    const std::string out = R"([{"kind": "error", "message": "no match for operator+",
        "locations": [{"caret": {"file": "x.cppt", "line": 1, "byte-column": 45}}],
        "children": [{"kind": "note", "message": "in instantiation of 'add<S>' requested here",
        "locations": [{"start": {"file": "x.cppt", "line": 3, "byte-column": 25}}]}]}])";
    const auto diags = parseCppDiagnosticsJson(out);
    ASSERT_EQ(diags.size(), 1u);
    ASSERT_EQ(diags[0].children.size(), 1u);
    EXPECT_EQ(diags[0].children[0].severity, Severity::Note);
    EXPECT_EQ(diags[0].children[0].line, 3u);
}

TEST(CppDiagnostics, EmptyAndNonJsonYieldNothing) {
    EXPECT_TRUE(parseCppDiagnosticsJson("").empty());
    EXPECT_TRUE(parseCppDiagnosticsJson("plain text\nno diagnostics here\n").empty());
    EXPECT_TRUE(parseCppDiagnosticsJson("make: *** [Makefile:12: executable] Error 1\n").empty());
}

// ═══════════════════════════════════════════════════════════════
//  parseCppDiagnosticsSarif — разбор SARIF 2.1.0 (clang)
// ═══════════════════════════════════════════════════════════════

TEST(CppDiagnostics, ParsesSarifErrorWithLocation) {
    const std::string out = "clang: note line\n"
                            R"({"version":"2.1.0","runs":[{"artifacts":[{"location":{"uri":"file:///tmp/build/prog.cppt"}}],)"
                            R"("results":[{"level":"error","message":{"text":"no matching constructor"},"ruleId":"err_x",)"
                            R"("locations":[{"physicalLocation":{"artifactLocation":{"index":0},)"
                            R"("region":{"startLine":12,"startColumn":34,"endLine":12,"endColumn":40}}}]}]}]})"
                            "\n2 errors generated.\n";
    const auto diags = parseCppDiagnosticsSarif(out);
    ASSERT_EQ(diags.size(), 1u);
    EXPECT_EQ(diags[0].file, "/tmp/build/prog.cppt");
    EXPECT_EQ(diags[0].line, 12u);
    EXPECT_EQ(diags[0].column, 34u);
    EXPECT_TRUE(diags[0].column_in_code_points);
    EXPECT_EQ(diags[0].severity, Severity::Error);
    EXPECT_EQ(diags[0].message, "no matching constructor");
    EXPECT_EQ(diags[0].option, "err_x");
}

TEST(CppDiagnostics, ParsesSarifNoteAndDecodesUri) {
    const std::string out = R"({"version":"2.1.0","runs":[{"artifacts":[],)"
                            R"("results":[{"level":"note","message":{"text":"in instantiation of 'add<S>'"},)"
                            R"("locations":[{"physicalLocation":{"artifactLocation":{"uri":"file:///tmp/a%20b/x.cppt"},)"
                            R"("region":{"startLine":3,"startColumn":1}}}]}]}]})";
    const auto diags = parseCppDiagnosticsSarif(out);
    ASSERT_EQ(diags.size(), 1u);
    EXPECT_EQ(diags[0].severity, Severity::Note);
    EXPECT_EQ(diags[0].file, "/tmp/a b/x.cppt");
}

TEST(CppDiagnostics, SarifNonSarifYieldsNothing) {
    EXPECT_TRUE(parseCppDiagnosticsSarif("[]").empty());
    EXPECT_TRUE(parseCppDiagnosticsSarif("plain text\nno diagnostics here\n").empty());
    EXPECT_TRUE(parseCppDiagnosticsSarif(R"({"version":"2.1.0"})").empty());
}
