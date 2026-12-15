// test/unit/driver/parse_test.cpp - unit-тесты arity-aware парсера драйвера (parseCommandLine).
#include "pipeline/cli.hpp"
#include "driver/cli.hpp"
#include "trust/default_compiler.h"
#include <gtest/gtest.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <unistd.h>

#include "test_data.hpp"

using namespace trust;

namespace {

// Создаёт временный trust-файл и возвращает путь к нему.
// Использует фиксированный каталог в _build (не уникальные временные имена).
std::string create_temp_trust_file() {
    static const std::string dir = trust::test::makeTestDataDir("pipeline_test").string();
    return dir + "/input.src";
}

static ParseResult do_parse(std::vector<const char*> args) {
    std::string temp_file = create_temp_trust_file();
    if (temp_file.empty()) {
        return {};
    }

    // Создаём input.src файл с минимальным содержимым
    {
        std::ofstream ofs(temp_file);
        if (!ofs) {
            return {};
        }
        ofs << "x := 42;\n";
    }

    // Заменяем "input.src" на реальный существующий файл
    std::vector<const char*> processed;
    for (auto& a : args) {
        if (a == std::string_view("input.src")) {
            processed.push_back(temp_file.c_str());
        } else {
            processed.push_back(a);
        }
    }

    std::vector<char*> argv;
    argv.reserve(processed.size());
    for (auto& a : processed) {
        argv.push_back(const_cast<char*>(a));
    }
    return parseCommandLine(std::span<char*>(argv.data(), argv.size()));
}
} // anonymous namespace

TEST(Parser, HelpShort) {
    auto r = do_parse({"trust", "-h"});
    EXPECT_TRUE(r.opts.help_requested);
    EXPECT_EQ(r.exit_code, 0);
}

TEST(Parser, HelpLong) {
    auto r = do_parse({"trust", "--help"});
    EXPECT_TRUE(r.opts.help_requested);
    EXPECT_EQ(r.exit_code, 0);
}

TEST(Parser, Version) {
    auto r = do_parse({"trust", "--version"});
    EXPECT_TRUE(r.opts.version_requested);
    EXPECT_EQ(r.exit_code, 0);
}

TEST(Parser, VerboseShort) {
    auto r = do_parse({"trust", "-v", "input.src"});
    EXPECT_TRUE(r.opts.verbose);
    EXPECT_FALSE(r.opts.quiet);
}

TEST(Parser, VerboseLong) {
    auto r = do_parse({"trust", "--verbose", "input.src"});
    EXPECT_TRUE(r.opts.verbose);
}

TEST(Parser, QuietShort) {
    auto r = do_parse({"trust", "-q", "input.src"});
    EXPECT_TRUE(r.opts.quiet);
}

TEST(Parser, QuietLong) {
    auto r = do_parse({"trust", "--quiet", "input.src"});
    EXPECT_TRUE(r.opts.quiet);
}

TEST(Parser, OutputShort) {
    auto r = do_parse({"trust", "-o", "output.cpp", "input.src"});
    EXPECT_EQ(r.opts.output_file, "output.cpp");
}

TEST(Parser, OutputLong) {
    auto r = do_parse({"trust", "--output", "output.cpp", "input.src"});
    EXPECT_EQ(r.opts.output_file, "output.cpp");
}

TEST(Parser, OutputEqualsForm) {
    auto r = do_parse({"trust", "--output=output.cpp", "input.src"});
    EXPECT_EQ(r.opts.output_file, "output.cpp");
}

TEST(Parser, EmitTokens) {
    auto r = do_parse({"trust", "--emit-tokens", "input.src"});
    EXPECT_TRUE(static_cast<int>(r.opts.emit_flags & EmitFlags::Tokens));
}

TEST(Parser, EmitMacros) {
    auto r = do_parse({"trust", "--emit-macros", "input.src"});
    EXPECT_TRUE(static_cast<int>(r.opts.emit_flags & EmitFlags::Macros));
}

TEST(Parser, EmitAST) {
    auto r = do_parse({"trust", "--emit-ast", "input.src"});
    EXPECT_TRUE(static_cast<int>(r.opts.emit_flags & EmitFlags::AST));
}

TEST(Parser, EmitCpp) {
    auto r = do_parse({"trust", "--emit-cpp", "input.src"});
    EXPECT_TRUE(static_cast<int>(r.opts.emit_flags & EmitFlags::Cpp));
}

TEST(Parser, InputFile) {
    auto r = do_parse({"trust", "input.src"});
    EXPECT_NE(r.opts.input_file, "");
    EXPECT_FALSE(r.opts.input_file.empty());
}

TEST(Parser, NoInputFile) {
    auto r = do_parse({"trust"});
    EXPECT_TRUE(r.opts.input_file.empty());
    EXPECT_EQ(r.exit_code, 1);
}

TEST(Parser, UnknownShort) {
    // Арity-aware парсер (как gcc/clang) ошибкой отклоняет неизвестные опции.
    auto r = do_parse({"trust", "-x", "input.src"});
    EXPECT_EQ(r.exit_code, 1);
}

TEST(Parser, CombinedFlags) {
    auto r = do_parse({"trust", "-v", "-q", "input.src"});
    EXPECT_TRUE(r.opts.verbose);
    EXPECT_TRUE(r.opts.quiet);
}

TEST(Parser, DiagOptionAsRemaining) {
    // -W<diagnostics> собираются в diag_args (применяются позже через Options::parseArgv).
    auto r = do_parse({"trust", "-Wunused-variable", "input.src"});
    bool found = false;
    for (auto& a : r.diag_args) {
        if (a == "-Wunused-variable") {
            found = true;
        }
    }
    EXPECT_TRUE(found);
}

TEST(Parser, TempDir) {
    auto r = do_parse({"trust", "--temp-dir", "/tmp/trust", "input.src"});
    EXPECT_EQ(r.opts.temp_dir, "/tmp/trust");
}

TEST(Parser, TempDirEqualsForm) {
    auto r = do_parse({"trust", "--temp-dir=/tmp/trust", "input.src"});
    EXPECT_EQ(r.opts.temp_dir, "/tmp/trust");
}

TEST(Parser, Compiler) {
    auto r = do_parse({"trust", "--compiler", "/usr/bin/g++", "input.src"});
    EXPECT_EQ(r.opts.compiler, "/usr/bin/g++");
}

TEST(Parser, CompilerEqualsForm) {
    auto r = do_parse({"trust", "--compiler=/usr/bin/g++", "input.src"});
    EXPECT_EQ(r.opts.compiler, "/usr/bin/g++");
}

TEST(Parser, CompilerDefault) {
    auto r = do_parse({"trust", "input.src"});
    // I-02/P-09: без `--compiler` компилятор выбирается АВТОВЫБОРОМ ($CXX/PATH/версии), а не
    // жёстко зашитым путём версии. Требование: путь не пуст (автовыбор нашёл исполняемый).
    EXPECT_FALSE(r.opts.compiler.empty());
}

TEST(Parser, CompileOpts) {
    auto r = do_parse({"trust", "--options", "-Wall -O2", "input.src"});
    EXPECT_EQ(r.opts.compiler_options, "-Wall -O2");
}

TEST(Parser, CompileOptsEqualsForm) {
    auto r = do_parse({"trust", "--options=-Wall -O2", "input.src"});
    EXPECT_EQ(r.opts.compiler_options, "-Wall -O2");
}

TEST(Parser, ObjectFileFlag) {
    auto r = do_parse({"trust", "-c", "input.src"});
    EXPECT_EQ(r.opts.compile_mode, CompileMode::ObjectFile);
}

TEST(Parser, ShouldCompileNoEmit) {
    auto r = do_parse({"trust", "input.src"});
    EXPECT_TRUE(r.opts.shouldCompile());
}

TEST(Parser, ShouldCompileWithEmitCpp) {
    auto r = do_parse({"trust", "--emit-cpp", "input.src"});
    EXPECT_FALSE(r.opts.shouldCompile());
}

TEST(Parser, ShouldCompileWithEmitFlags) {
    auto r = do_parse({"trust", "--emit-ast", "--emit-cpp", "input.src"});
    EXPECT_FALSE(r.opts.shouldCompile());
}

TEST(Parser, CombinedCompileOptions) {
    auto r = do_parse({"trust", "-c", "--compiler=/usr/bin/g++", "--temp-dir=/tmp", "--options=-O2", "input.src"});
    EXPECT_EQ(r.opts.compile_mode, CompileMode::ObjectFile);
    EXPECT_EQ(r.opts.compiler, "/usr/bin/g++");
    EXPECT_EQ(r.opts.temp_dir, "/tmp");
    EXPECT_EQ(r.opts.compiler_options, "-O2");
    EXPECT_TRUE(r.opts.shouldCompile());
}

TEST(Parser, StaticLibShort) {
    auto r = do_parse({"trust", "-a", "input.src"});
    EXPECT_EQ(r.opts.compile_mode, CompileMode::StaticLib);
    EXPECT_NE(r.opts.compile_mode, CompileMode::SharedLib);
}

TEST(Parser, StaticLibLong) {
    auto r = do_parse({"trust", "--static-lib", "input.src"});
    EXPECT_EQ(r.opts.compile_mode, CompileMode::StaticLib);
}

TEST(Parser, SharedLibLong) {
    auto r = do_parse({"trust", "--shared-lib", "input.src"});
    EXPECT_EQ(r.opts.compile_mode, CompileMode::SharedLib);
}

// -l<name> теперь (по конвенции gcc/clang) - библиотека линковки, а не shared-lib.
// Повторяемые -l накапливаются в link_libs_cli (пересечение с @[link@] из исходника).
TEST(Parser, LinkLibParsing) {
    auto r = do_parse({"trust", "-l", "mylib", "-l", "gmp", "-L", "/opt/libs", "input.src"});
    EXPECT_EQ(r.opts.compile_mode, CompileMode::Executable);
    ASSERT_EQ(r.opts.link_libs_cli.size(), 2u);
    EXPECT_EQ(r.opts.link_libs_cli[0], "mylib");
    EXPECT_EQ(r.opts.link_libs_cli[1], "gmp");
    ASSERT_EQ(r.opts.link_dirs.size(), 1u);
    EXPECT_EQ(r.opts.link_dirs[0], "/opt/libs");
}

TEST(Parser, DriverHelpGroupedByCategory) {
    // Справка генерируется из таблицы DriverOption и сгруппирована по категориям.
    const std::string help = driverHelp();
    EXPECT_NE(help.find("General:"), std::string::npos);
    EXPECT_NE(help.find("Input & Output:"), std::string::npos);
    EXPECT_NE(help.find("Compilation model:"), std::string::npos);
    EXPECT_NE(help.find("Linking:"), std::string::npos);
    EXPECT_NE(help.find("--shared-lib"), std::string::npos);
    EXPECT_NE(help.find("-l"), std::string::npos);
}

TEST(Parser, CompletionTokens) {
    // Списки для shell-completion берутся из той же таблицы DriverOption.
    const std::vector<std::string> opts = driverOptionTokens();
    EXPECT_NE(std::find(opts.begin(), opts.end(), "--format"), opts.end());
    EXPECT_NE(std::find(opts.begin(), opts.end(), "--keywords"), opts.end());
    EXPECT_NE(std::find(opts.begin(), opts.end(), "-o"), opts.end());

    // --complete-files: только опции со значением-файлом/путём (type ∈ {file,dir,path}).
    const std::vector<std::string> files = driverFileValueTokens();
    EXPECT_NE(std::find(files.begin(), files.end(), "--format-config"), files.end());
    EXPECT_NE(std::find(files.begin(), files.end(), "--dsl"), files.end());
    EXPECT_NE(std::find(files.begin(), files.end(), "-o"), files.end());
    // value-опции, НЕ являющиеся файлом/путём, в список не входят.
    EXPECT_EQ(std::find(files.begin(), files.end(), "--keywords"), files.end());
    EXPECT_EQ(std::find(files.begin(), files.end(), "--format-style"), files.end());
    EXPECT_EQ(std::find(files.begin(), files.end(), "--options"), files.end());
    EXPECT_EQ(std::find(files.begin(), files.end(), "--link-runtime"), files.end());
}

TEST(Parser, DslDefault) {
    auto r = do_parse({"trust", "input.src"});
    EXPECT_FALSE(r.opts.no_dsl);
    EXPECT_TRUE(r.opts.dsl_file.empty());
}

TEST(Parser, DslWithValue) {
    auto r = do_parse({"trust", "--dsl", "custom.src", "input.src"});
    EXPECT_EQ(r.opts.dsl_file, "custom.src");
    EXPECT_FALSE(r.opts.no_dsl);
}

TEST(Parser, DslEqualsForm) {
    auto r = do_parse({"trust", "--dsl=custom.src", "input.src"});
    EXPECT_EQ(r.opts.dsl_file, "custom.src");
    EXPECT_FALSE(r.opts.no_dsl);
}

TEST(Parser, NoDsl) {
    auto r = do_parse({"trust", "--no-dsl", "input.src"});
    EXPECT_TRUE(r.opts.no_dsl);
    EXPECT_TRUE(r.opts.dsl_file.empty());
}

TEST(Parser, DslAndNoDslConflict) {
    auto r = do_parse({"trust", "--dsl", "custom.src", "--no-dsl", "input.src"});
    EXPECT_EQ(r.exit_code, 1);
}

// -- Лимит ошибок: поведенческая опция (не severity) в форме clang/gcc `-f<name>=<value>`. --
TEST(Parser, ErrorLimitLongEquals) {
    auto r = do_parse({"trust", "--error-limit=5", "input.src"});
    ASSERT_TRUE(r.opts.error_limit.has_value());
    EXPECT_EQ(*r.opts.error_limit, 5u);
    EXPECT_EQ(r.exit_code, 0);
}

TEST(Parser, ErrorLimitShortFEquals) {
    auto r = do_parse({"trust", "-ferror-limit=7", "input.src"});
    ASSERT_TRUE(r.opts.error_limit.has_value());
    EXPECT_EQ(*r.opts.error_limit, 7u);
    EXPECT_EQ(r.exit_code, 0);
}

TEST(Parser, ErrorLimitZeroDisables) {
    auto r = do_parse({"trust", "-ferror-limit=0", "input.src"});
    ASSERT_TRUE(r.opts.error_limit.has_value());
    EXPECT_EQ(*r.opts.error_limit, 0u);
}

TEST(Parser, ErrorLimitRejectsInvalidValues) {
    EXPECT_EQ(do_parse({"trust", "-ferror-limit=abc", "input.src"}).exit_code, 1);
    EXPECT_EQ(do_parse({"trust", "-ferror-limit=-1", "input.src"}).exit_code, 1);
    EXPECT_EQ(do_parse({"trust", "-ferror-limit=", "input.src"}).exit_code, 1);
    EXPECT_EQ(do_parse({"trust", "-ferror-limit", "input.src"}).exit_code, 1);
    EXPECT_EQ(do_parse({"trust", "-fno-error-limit", "input.src"}).exit_code, 1);
}

// -f<name>=<value> поддерживается и для -fsync-deadlock=<time>.
TEST(Parser, SyncDeadlockShortFEquals) {
    auto r = do_parse({"trust", "-fsync-deadlock=5s", "input.src"});
    EXPECT_EQ(r.opts.sync_deadlock_timeout, "5s");
    EXPECT_EQ(r.exit_code, 0);
}
