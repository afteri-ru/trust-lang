#include "diag/diag.hpp"
#include "diag/options.hpp"
#include "semantic/diag.hpp"
#include "transpiler/emit/diag.hpp"
#include "diag/base_diags.hpp"

#include <gtest/gtest.h>

#include <sstream>

using namespace trust;

TEST(Options, DefaultValues) {
    DiagnosticEngine diag;
    Options opts(diag);
    opts.add(semantic::DiagId::UnusedVariable);
    EXPECT_EQ(opts.get(semantic::DiagId::UnusedVariable), Severity::Warning);
}

TEST(Options, CustomDefault) {
    DiagnosticEngine diag;
    Options opts(diag);
    opts.add(semantic::DiagId::Format); // default Error
    EXPECT_EQ(opts.get(semantic::DiagId::Format), Severity::Error);
}

TEST(Options, SetAndGet) {
    DiagnosticEngine diag;
    Options opts(diag);
    opts.add(semantic::DiagId::UnusedVariable);
    opts.set(semantic::DiagId::UnusedVariable, Severity::Fatal);
    EXPECT_EQ(opts.get(semantic::DiagId::UnusedVariable), Severity::Fatal);
}

TEST(Options, SetAndGetByName) {
    DiagnosticEngine diag;
    Options opts(diag);
    opts.add(semantic::DiagId::UnusedVariable);
    opts.setByName("unused-variable", Severity::Fatal);
    EXPECT_EQ(opts.getByName("unused-variable"), Severity::Fatal);
}

TEST(Options, SeverityFatal) {
    DiagnosticEngine diag;
    Options opts(diag);
    opts.add(semantic::DiagId::UnusedVariable);
    opts.set(semantic::DiagId::UnusedVariable, Severity::Fatal);
    EXPECT_EQ(opts.get(semantic::DiagId::UnusedVariable), Severity::Fatal);
    EXPECT_EQ(opts.getByName("unused-variable"), Severity::Fatal);
}

TEST(Options, SeverityIgnored) {
    DiagnosticEngine diag;
    Options opts(diag);
    opts.add(semantic::DiagId::UnusedVariable);
    opts.set(semantic::DiagId::UnusedVariable, Severity::Ignore);
    EXPECT_EQ(opts.get(semantic::DiagId::UnusedVariable), Severity::Ignore);
    EXPECT_EQ(opts.getByName("unused-variable"), Severity::Ignore);
}

TEST(Options, IsRegistered) {
    DiagnosticEngine diag;
    Options opts(diag);
    opts.add(semantic::DiagId::UnusedVariable);
    EXPECT_TRUE(opts.isRegistered(semantic::DiagId::UnusedVariable));
    EXPECT_TRUE(opts.isRegisteredByName("unused-variable"));
    EXPECT_FALSE(opts.isRegisteredByName("unknown"));
}

TEST(Options, DiagName) {
    EXPECT_EQ(diagName(semantic::DiagId::UnusedVariable), "unused-variable");
    EXPECT_EQ(diagName(semantic::DiagId::UnusedParameter), "unused-parameter");
    EXPECT_EQ(diagName(diag::DiagId::Deprecated), "deprecated");
    EXPECT_EQ(diagName(semantic::DiagId::WidenAny), "widen-any");
}

TEST(Options, UnusedParameterSeparateDiagnostic) {
    DiagnosticEngine diag;
    Options opts(diag);
    opts.add(semantic::DiagId::UnusedVariable);
    opts.add(semantic::DiagId::UnusedParameter);
    opts.set(semantic::DiagId::UnusedVariable, Severity::Ignore);
    EXPECT_EQ(opts.get(semantic::DiagId::UnusedVariable), Severity::Ignore);
    EXPECT_EQ(opts.get(semantic::DiagId::UnusedParameter), Severity::Warning); // не затронут
}

TEST(Options, PushPopSeverity) {
    DiagnosticEngine diag;
    Options opts(diag);
    opts.add(semantic::DiagId::UnusedVariable);
    opts.set(semantic::DiagId::UnusedVariable, Severity::Fatal);
    opts.pushSource();
    opts.setSource(semantic::DiagId::UnusedVariable, Severity::Error, MapperRange{});
    EXPECT_EQ(opts.get(semantic::DiagId::UnusedVariable), Severity::Error);
    opts.popSource(MapperRange{});
    EXPECT_EQ(opts.get(semantic::DiagId::UnusedVariable), Severity::Fatal);
}

TEST(Options, PushPopMultipleOptions) {
    DiagnosticEngine diag;
    Options opts(diag);
    opts.add(semantic::DiagId::UnusedVariable);
    opts.add(diag::DiagId::Deprecated);
    opts.add(semantic::DiagId::UnusedParameter);
    opts.set(semantic::DiagId::UnusedVariable, Severity::Fatal);
    opts.set(diag::DiagId::Deprecated, Severity::Error);
    opts.set(semantic::DiagId::UnusedParameter, Severity::Fatal);

    opts.pushSource();
    opts.setSource(semantic::DiagId::UnusedVariable, Severity::Warning, MapperRange{});
    opts.setSource(diag::DiagId::Deprecated, Severity::Warning, MapperRange{});
    EXPECT_EQ(opts.get(semantic::DiagId::UnusedVariable), Severity::Warning);
    EXPECT_EQ(opts.get(diag::DiagId::Deprecated), Severity::Warning);
    EXPECT_EQ(opts.get(semantic::DiagId::UnusedParameter), Severity::Fatal); // не затронут

    opts.popSource(MapperRange{});
    EXPECT_EQ(opts.get(semantic::DiagId::UnusedVariable), Severity::Fatal);
    EXPECT_EQ(opts.get(diag::DiagId::Deprecated), Severity::Error);
    EXPECT_EQ(opts.get(semantic::DiagId::UnusedParameter), Severity::Fatal);
}

namespace {
MapperRange pointRange(std::size_t fileIdx, std::size_t off) {
    const MapperLocation loc = MapperLocation::makeLoc(MapperFile::make_input(fileIdx), off);
    return MapperRange{loc, loc};
}
} // namespace

TEST(Options, PositionalSeverityByLocation) {
    DiagnosticEngine diag;
    Options opts(diag);
    opts.add(semantic::DiagId::UnusedVariable); // default Warning
    opts.pushSource();
    opts.setSource(semantic::DiagId::UnusedVariable, Severity::Ignore, pointRange(0, 10));
    opts.popSource(pointRange(0, 50));

    // До первого перехода — база; внутри push/pop-региона — ignore; после pop — снова база.
    EXPECT_EQ(opts.getByNameAt("unused-variable", pointRange(0, 5)), Severity::Warning);
    EXPECT_EQ(opts.getByNameAt("unused-variable", pointRange(0, 20)), Severity::Ignore);
    EXPECT_EQ(opts.getByNameAt("unused-variable", pointRange(0, 60)), Severity::Warning);
    // Живое (текущее) состояние после pop — база.
    EXPECT_EQ(opts.get(semantic::DiagId::UnusedVariable), Severity::Warning);
}

TEST(Options, PositionalSeverityFileIsolation) {
    DiagnosticEngine diag;
    Options opts(diag);
    opts.add(semantic::DiagId::UnusedVariable);
    opts.setSource(semantic::DiagId::UnusedVariable, Severity::Error, pointRange(0, 10));
    opts.setSource(semantic::DiagId::UnusedVariable, Severity::Ignore, pointRange(1, 10));

    // Файлы независимы: позиция в файле 0 не видит переход файла 1 и наоборот.
    EXPECT_EQ(opts.getByNameAt("unused-variable", pointRange(0, 5)), Severity::Warning);
    EXPECT_EQ(opts.getByNameAt("unused-variable", pointRange(0, 20)), Severity::Error);
    EXPECT_EQ(opts.getByNameAt("unused-variable", pointRange(1, 5)), Severity::Warning);
    EXPECT_EQ(opts.getByNameAt("unused-variable", pointRange(1, 20)), Severity::Ignore);
}

TEST(Options, PositionalFallbackInvalidRangeAndUnknownFile) {
    DiagnosticEngine diag;
    Options opts(diag);
    opts.add(semantic::DiagId::UnusedVariable);
    opts.pushSource();
    opts.setSource(semantic::DiagId::UnusedVariable, Severity::Ignore, pointRange(0, 10));

    // invalid range и файл без переходов → текущее (живое) состояние.
    EXPECT_EQ(opts.getByNameAt("unused-variable", MapperRange{}), Severity::Ignore);
    EXPECT_EQ(opts.getByNameAt("unused-variable", pointRange(5, 20)), Severity::Ignore);
    // Файл с переходами, но позиция до первого перехода → база.
    EXPECT_EQ(opts.getByNameAt("unused-variable", pointRange(0, 5)), Severity::Warning);
}

TEST(Options, PopSourceWithoutPushThrows) {
    DiagnosticEngine diag;
    Options opts(diag);
    EXPECT_THROW(opts.popSource(MapperRange{}), std::runtime_error);
}

TEST(Options, PositionalSeverityWithWerror) {
    DiagnosticEngine diag;
    Options opts(diag);
    opts.add(semantic::DiagId::UnusedVariable);
    char* argv[] = {const_cast<char*>("-Werror")};
    opts.parseArgv(argv);
    // База Warning повышается до Error; source-override действует поверх базы.
    EXPECT_EQ(opts.getByNameAt("unused-variable", pointRange(0, 5)), Severity::Error);
    opts.setSource(semantic::DiagId::UnusedVariable, Severity::Ignore, pointRange(0, 10));
    EXPECT_EQ(opts.getByNameAt("unused-variable", pointRange(0, 20)), Severity::Ignore);
    opts.setSource(semantic::DiagId::UnusedVariable, Severity::Warning, pointRange(0, 30));
    EXPECT_EQ(opts.getByNameAt("unused-variable", pointRange(0, 40)), Severity::Error);
}

TEST(Options, WarnGroupFromCli) {
    EXPECT_EQ(Options::warnGroupFromCli("all"), WG_Wall);
    EXPECT_EQ(Options::warnGroupFromCli("extra"), WG_Wextra);
    EXPECT_EQ(Options::warnGroupFromCli("pedantic"), WG_Wpedantic);
    EXPECT_EQ(Options::warnGroupFromCli("unused"), WG_Wunused);
    EXPECT_EQ(Options::warnGroupFromCli("bogus"), WG_None);
}

TEST(Options, WarnGroupsMembership) {
    DiagnosticEngine diag;
    Options opts(diag);
    opts.add(semantic::DiagId::UnusedVariable); // Wall|Wextra|Wunused
    opts.add(semantic::DiagId::WidenAny);       // Wextra|Wconversion
    EXPECT_NE(static_cast<unsigned>(opts.warnGroups(semantic::DiagId::UnusedVariable)) & static_cast<unsigned>(WG_Wall), 0u);
    EXPECT_NE(static_cast<unsigned>(opts.warnGroups(semantic::DiagId::UnusedVariable)) & static_cast<unsigned>(WG_Wunused), 0u);
    EXPECT_EQ(static_cast<unsigned>(opts.warnGroups(semantic::DiagId::WidenAny)) & static_cast<unsigned>(WG_Wall), 0u);
}

TEST(Options, ParseArgv_WallEnablesAllToDefault) {
    DiagnosticEngine diag;
    Options opts(diag);
    opts.add(semantic::DiagId::UnusedVariable);
    opts.add(diag::DiagId::Deprecated);
    char* argv[] = {const_cast<char*>("-Wunused-variable=ignore"), const_cast<char*>("-Wall")};
    opts.parseArgv(argv);
    EXPECT_EQ(opts.get(semantic::DiagId::UnusedVariable), Severity::Warning);
    EXPECT_EQ(opts.get(diag::DiagId::Deprecated), Severity::Warning);
}

TEST(Options, ParseArgv_WextraEnablesAll) {
    DiagnosticEngine diag;
    Options opts(diag);
    opts.add(semantic::DiagId::UnusedVariable);
    char* argv[] = {const_cast<char*>("-Wunused-variable=ignore"), const_cast<char*>("-Wextra")};
    opts.parseArgv(argv);
    EXPECT_EQ(opts.get(semantic::DiagId::UnusedVariable), Severity::Warning);
}

TEST(Options, ParseArgv_WallOnlyAffectsWallGroup) {
    DiagnosticEngine diag;
    Options opts(diag);
    opts.add(semantic::DiagId::UnusedVariable); // in Wall
    opts.add(semantic::DiagId::WidenAny);       // NOT in Wall (Wextra|Wconversion)
    char* argv[] = {const_cast<char*>("-Wunused-variable=ignore"), const_cast<char*>("-Wwiden-any=ignore"), const_cast<char*>("-Wall")};
    opts.parseArgv(argv);
    EXPECT_EQ(opts.get(semantic::DiagId::UnusedVariable), Severity::Warning);
    EXPECT_EQ(opts.get(semantic::DiagId::WidenAny), Severity::Ignore);
}

TEST(Options, ParseArgv_WunusedGroup) {
    DiagnosticEngine diag;
    Options opts(diag);
    opts.add(semantic::DiagId::UnusedVariable); // in Wunused
    opts.add(diag::DiagId::Deprecated);         // not in Wunused
    char* argv[] = {const_cast<char*>("-Wunused-variable=ignore"), const_cast<char*>("-Wdeprecated=ignore"), const_cast<char*>("-Wunused")};
    opts.parseArgv(argv);
    EXPECT_EQ(opts.get(semantic::DiagId::UnusedVariable), Severity::Warning);
    EXPECT_EQ(opts.get(diag::DiagId::Deprecated), Severity::Ignore);
}

TEST(Options, ParseArgv_WnoGroupDisables) {
    DiagnosticEngine diag;
    Options opts(diag);
    opts.add(semantic::DiagId::UnusedVariable); // in Wunused
    char* argv[] = {const_cast<char*>("-Wno-unused")};
    opts.parseArgv(argv);
    EXPECT_EQ(opts.get(semantic::DiagId::UnusedVariable), Severity::Ignore);
}

TEST(Options, ParseArgvWnoSeverityDisables) {
    // `-Wno-<name>` выключает severity-диагностику (Severity::Ignore), стиль clang/gcc.
    // Используются НЕ-групповые имена (embed/solver/sigil/unused-variable - не WarnGroup).
    DiagnosticEngine diag;
    Options opts(diag);
    opts.add(semantic::DiagId::UnusedVariable); // default Warning
    opts.add(semantic::DiagId::Embed);          // default Warning
    opts.add(diag::DiagId::NoSigil);            // default Warning
    opts.add(semantic::DiagId::Solver);         // default Warning
    char* argv[] = {const_cast<char*>("-Wno-unused-variable"), const_cast<char*>("-Wno-embed"), const_cast<char*>("-Wno-sigil"),
                    const_cast<char*>("-Wno-solver")};
    opts.parseArgv(argv);
    EXPECT_EQ(opts.get(semantic::DiagId::UnusedVariable), Severity::Ignore);
    EXPECT_EQ(opts.get(semantic::DiagId::Embed), Severity::Ignore);
    EXPECT_EQ(opts.get(diag::DiagId::NoSigil), Severity::Ignore);
    EXPECT_EQ(opts.get(semantic::DiagId::Solver), Severity::Ignore);
}

TEST(Options, ParseArgvWSeverityReenablesToDefault) {
    // `-W<name>` (без =) возвращает severity-диагностику к уровню по умолчанию (после =ignore),
    // стиль clang/gcc. `unused-variable` - не-групповое имя (группа - `unused`).
    DiagnosticEngine diag;
    Options opts(diag);
    opts.add(semantic::DiagId::UnusedVariable); // default Warning
    opts.add(semantic::DiagId::Format);         // default Error (группа `format`, обрабатывается отдельно)
    char* argv[] = {const_cast<char*>("-Wunused-variable=ignore"), const_cast<char*>("-Wunused-variable"), const_cast<char*>("-Wformat=ignore"),
                    const_cast<char*>("-Wformat")};
    opts.parseArgv(argv);
    EXPECT_EQ(opts.get(semantic::DiagId::UnusedVariable), Severity::Warning);
    EXPECT_EQ(opts.get(semantic::DiagId::Format), Severity::Error);
}

TEST(Options, WerrorPromotesWarnings) {
    DiagnosticEngine diag;
    Options opts(diag);
    opts.add(semantic::DiagId::UnusedVariable);
    char* argv[] = {const_cast<char*>("-Werror")};
    opts.parseArgv(argv);
    EXPECT_EQ(opts.get(semantic::DiagId::UnusedVariable), Severity::Error);
    // -Wno-error возвращает обратно.
    char* argv2[] = {const_cast<char*>("-Wno-error")};
    opts.parseArgv(argv2);
    EXPECT_EQ(opts.get(semantic::DiagId::UnusedVariable), Severity::Warning);
}

TEST(Options, HelpTopicDetection) {
    DiagnosticEngine diag;
    Options opts(diag);
    // По умолчанию справка не запрошена.
    EXPECT_FALSE(opts.helpRequested());
    EXPECT_EQ(opts.helpTopic(), Options::HelpTopic::None);

    // -Whelp — справка по диагностикам.
    char* argv1[] = {const_cast<char*>("-Whelp")};
    opts.parseArgv(argv1);
    EXPECT_TRUE(opts.helpRequested());
    EXPECT_EQ(opts.helpTopic(), Options::HelpTopic::Diagnostics);
}

TEST(Options, HelpTopicDsl) {
    DiagnosticEngine diag;
    Options opts(diag);
    // -Whelp-dsl — справка по макросам загруженного DSL.
    char* argv[] = {const_cast<char*>("-Whelp-dsl")};
    opts.parseArgv(argv);
    EXPECT_TRUE(opts.helpRequested());
    EXPECT_EQ(opts.helpTopic(), Options::HelpTopic::DslMacros);
}
TEST(Options, HelpTopicDslFull) {
    DiagnosticEngine diag;
    Options opts(diag);
    // -Whelp-dsl-full — те же макросы, но с ПОЛНЫМ текстом доков (не только первая строка).
    char* argv[] = {const_cast<char*>("-Whelp-dsl-full")};
    opts.parseArgv(argv);
    EXPECT_TRUE(opts.helpRequested());
    EXPECT_EQ(opts.helpTopic(), Options::HelpTopic::DslMacrosFull);
}

TEST(Options, HelpTopicPredefMacros) {
    DiagnosticEngine diag;
    Options opts(diag);
    // -Whelp-predef-macros — справка по предопределённым макросам @__...__.
    char* argv[] = {const_cast<char*>("-Whelp-predef-macros")};
    opts.parseArgv(argv);
    EXPECT_TRUE(opts.helpRequested());
    EXPECT_EQ(opts.helpTopic(), Options::HelpTopic::PredefMacros);
}

TEST(Options, HelpTopicKeywords) {
    DiagnosticEngine diag;
    Options opts(diag);
    // -Whelp-keywords — эффективный список ключевых слов (без '@').
    char* argv[] = {const_cast<char*>("-Whelp-keywords")};
    opts.parseArgv(argv);
    EXPECT_TRUE(opts.helpRequested());
    EXPECT_EQ(opts.helpTopic(), Options::HelpTopic::Keywords);
}

TEST(Options, PrintHelpContainsDiagnostics) {
    DiagnosticEngine diag;
    Options opts(diag);
    opts.add(semantic::DiagId::UnusedVariable);
    opts.addFlag(semantic::FlagKind::Lint);
    opts.addFlag(transpiler::FlagKind::Comments);
    std::ostringstream os;
    opts.printHelp(os);
    const std::string s = os.str();
    EXPECT_NE(s.find("-Wunused-variable"), std::string::npos);
    EXPECT_NE(s.find("-Whelp"), std::string::npos);
    EXPECT_NE(s.find("Diagnostics:"), std::string::npos);
    EXPECT_NE(s.find("Analysis flags:"), std::string::npos);
    EXPECT_NE(s.find("Codegen flags:"), std::string::npos);
    EXPECT_NE(s.find("Unused variable"), std::string::npos);
    EXPECT_NE(s.find("Lint analyzer"), std::string::npos);
}

TEST(Options, FlagCommentsNonW) {
    DiagnosticEngine diag;
    Options opts(diag);
    // Comments — поведенческий флаг (НЕ управляется через -W): регистрируется через addFlagNonw.
    opts.addFlagNonw(transpiler::FlagKind::Comments);
    EXPECT_FALSE(opts.isEnabled(transpiler::FlagKind::Comments));
    EXPECT_TRUE(opts.setEnabledByName("comments", true));
    EXPECT_TRUE(opts.isEnabled(transpiler::FlagKind::Comments));
    // -Wcomments для non-W флага — неизвестная опция (бросает invalid_argument).
    {
        char a[] = "-Wcomments";
        char* argv[] = {a};
        EXPECT_THROW(opts.parseArgv(argv), std::invalid_argument);
    }
    EXPECT_FALSE(opts.setEnabledByName("unknown-flag", true));
}

TEST(Options, FlagBacktrace) {
    DiagnosticEngine diag;
    Options opts(diag);
    opts.addFlag(transpiler::FlagKind::Backtrace);
    EXPECT_FALSE(opts.isEnabled(transpiler::FlagKind::Backtrace));
    {
        char a[] = "-Wbacktrace";
        char* argv[] = {a};
        auto r = opts.parseArgv(argv);
        EXPECT_TRUE(opts.isEnabled(transpiler::FlagKind::Backtrace));
        EXPECT_TRUE(r.empty());
    }
    {
        char a[] = "-Wno-backtrace";
        char* argv[] = {a};
        auto r = opts.parseArgv(argv);
        EXPECT_FALSE(opts.isEnabled(transpiler::FlagKind::Backtrace));
        EXPECT_TRUE(r.empty());
    }
    EXPECT_TRUE(opts.setEnabledByName("backtrace", true));
    EXPECT_TRUE(opts.isEnabledByName("backtrace"));
}

TEST(Options, ParseArgvFlagNegate) {
    DiagnosticEngine diag;
    Options opts(diag);
    opts.addFlag(transpiler::FlagKind::Backtrace);
    char a[] = "-Wno-backtrace";
    char* argv[] = {a};
    auto rest = opts.parseArgv(argv);
    EXPECT_FALSE(opts.isEnabled(transpiler::FlagKind::Backtrace));
    EXPECT_TRUE(rest.empty());
}

TEST(Options, ParseArgvFlagWithValue) {
    DiagnosticEngine diag;
    Options opts(diag);
    opts.addFlag(semantic::FlagKind::Lint);
    char a[] = "-Wlint=aggressive";
    char* argv[] = {a};
    auto rest = opts.parseArgv(argv);
    EXPECT_TRUE(opts.isEnabled(semantic::FlagKind::Lint));
    ASSERT_TRUE(opts.flagValue(semantic::FlagKind::Lint).has_value());
    EXPECT_EQ(*opts.flagValue(semantic::FlagKind::Lint), "aggressive");
    EXPECT_TRUE(rest.empty());
}

TEST(Options, FlagValueSetReset) {
    DiagnosticEngine diag;
    Options opts(diag);
    opts.addFlag(semantic::FlagKind::Lint);
    EXPECT_FALSE(opts.flagValue(semantic::FlagKind::Lint).has_value());
    opts.setFlagValueByName("lint", "strict");
    EXPECT_TRUE(opts.isEnabled(semantic::FlagKind::Lint));
    ASSERT_TRUE(opts.flagValue(semantic::FlagKind::Lint).has_value());
    EXPECT_EQ(*opts.flagValue(semantic::FlagKind::Lint), "strict");
    opts.setEnabledByName("lint", false);
    EXPECT_FALSE(opts.isEnabled(semantic::FlagKind::Lint));
    EXPECT_FALSE(opts.flagValue(semantic::FlagKind::Lint).has_value());
}

TEST(Options, FlagValuePushPop) {
    DiagnosticEngine diag;
    Options opts(diag);
    opts.addFlag(semantic::FlagKind::Lint);
    opts.setFlagValueByName("lint", "basic");
    opts.pushSource();
    opts.setFlagValueByName("lint", "aggressive");
    EXPECT_EQ(*opts.flagValue(semantic::FlagKind::Lint), "aggressive");
    opts.popSource(MapperRange{});
    ASSERT_TRUE(opts.flagValue(semantic::FlagKind::Lint).has_value());
    EXPECT_EQ(*opts.flagValue(semantic::FlagKind::Lint), "basic");
    EXPECT_TRUE(opts.isEnabled(semantic::FlagKind::Lint));
}
