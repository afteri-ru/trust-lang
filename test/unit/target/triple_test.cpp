// Целевой triple — единый владелец `target` (llvm::Triple). Проверяем классификацию OS/arch,
// нормализацию и ширину wchar_t из единой X-macro таблицы.
#include <gtest/gtest.h>

#include "target/triple.hpp"

using namespace trust;

TEST(TripleParse, WindowsTriple) {
    const ParsedTriple p = parseTriple("x86_64-pc-windows-msvc");
    EXPECT_EQ(p.osKind, TargetOs::Windows);
    EXPECT_EQ(p.os, "windows");
    EXPECT_EQ(p.arch, "x86_64");
    EXPECT_EQ(p.wcharWidth, 16u);
}

TEST(TripleParse, LinuxTriple) {
    const ParsedTriple p = parseTriple("x86_64-unknown-linux-gnu");
    EXPECT_EQ(p.osKind, TargetOs::Linux);
    EXPECT_EQ(p.os, "linux");
    EXPECT_EQ(p.arch, "x86_64");
    EXPECT_EQ(p.wcharWidth, 32u);
}

TEST(TripleParse, DarwinTriple) {
    const ParsedTriple p = parseTriple("arm64-apple-darwin");
    EXPECT_EQ(p.osKind, TargetOs::Darwin);
    EXPECT_EQ(p.os, "darwin");
    EXPECT_FALSE(p.arch.empty());
    EXPECT_EQ(p.wcharWidth, 32u);
}

TEST(TripleParse, AndroidIsClassifiedByEnvironment) {
    // Android — environment LLVM-трипла (OS остаётся Linux); классифицируется по isAndroid().
    const ParsedTriple p = parseTriple("aarch64-linux-android");
    EXPECT_EQ(p.osKind, TargetOs::Android);
    EXPECT_EQ(p.os, "android");
}

TEST(TripleParse, UnsupportedOsIsUnknown) {
    EXPECT_EQ(parseTriple("x86_64-unknown-plan9").osKind, TargetOs::Unknown);
}

TEST(TripleParse, HostTripleIsParsable) {
    const ParsedTriple p = parseTriple(hostTriple());
    EXPECT_NE(p.osKind, TargetOs::Unknown);
    EXPECT_FALSE(p.arch.empty());
}