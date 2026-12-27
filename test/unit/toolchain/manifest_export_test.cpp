// test/unit/toolchain/manifest_export_test.cpp
// Манифесты подключения (--emit-pkg-config/cmake/meson): абсолютные include/prefix, архив при `-o`,
// `-pthread`/`Threads::Threads` при stdlib.
#include "toolchain/build.hpp"
#include "gtest/gtest.h"

#include <filesystem>
#include <string>

namespace trust::toolchain {
namespace {

BuildRequest makeSpec() {
    BuildRequest spec;
    spec.cpptPath = std::filesystem::temp_directory_path() / "trust_manifest_test" / "build" / "main.cppt";
    spec.cppStandard = "c++23";
    spec.includeDirs = {"relative_inc"};
    spec.outputFile = std::filesystem::temp_directory_path() / "trust_manifest_test" / "libb.a";
    return spec;
}

BuildInputs makeInputs() {
    BuildInputs inputs;
    inputs.stdlibDir = std::filesystem::temp_directory_path() / "trust_manifest_test" / "build" / "stdlib";
    inputs.linkPlan.includes = {"stdlib/include"};
    return inputs;
}

TEST(ManifestExportTest, PkgConfigHasAbsolutePathsArchiveAndPthread) {
    const BuildRequest spec = makeSpec();
    const BuildInputs inputs = makeInputs();
    const std::string pc = composePkgConfig("fb24", spec, inputs);
    EXPECT_NE(pc.find("prefix=/"), std::string::npos);
    EXPECT_NE(pc.find("-L"), std::string::npos);
    EXPECT_NE(pc.find("-lb"), std::string::npos);
    EXPECT_NE(pc.find("-pthread"), std::string::npos);
    EXPECT_NE(pc.find("Cflags: -std=c++23 -I/"), std::string::npos);
    EXPECT_EQ(pc.find("-Irelative_inc"), std::string::npos);
}

TEST(ManifestExportTest, CmakeImportedArchiveWithThreads) {
    const BuildRequest spec = makeSpec();
    const BuildInputs inputs = makeInputs();
    const std::string cm = composeCmakeExport("fb24", spec, inputs);
    EXPECT_NE(cm.find("add_library(fb24 STATIC IMPORTED)"), std::string::npos);
    EXPECT_NE(cm.find("IMPORTED_LOCATION"), std::string::npos);
    EXPECT_NE(cm.find("libb.a"), std::string::npos);
    EXPECT_NE(cm.find("find_package(Threads REQUIRED)"), std::string::npos);
    EXPECT_NE(cm.find("Threads::Threads"), std::string::npos);
}

TEST(ManifestExportTest, MesonReferencesArchiveAndPthread) {
    const BuildRequest spec = makeSpec();
    const BuildInputs inputs = makeInputs();
    const std::string ms = composeMesonExport("fb24", spec, inputs);
    EXPECT_NE(ms.find("libb.a"), std::string::npos);
    EXPECT_NE(ms.find("-pthread"), std::string::npos);
    EXPECT_NE(ms.find("include_directories('.'"), std::string::npos);
}

TEST(ManifestExportTest, WithoutArchiveCmakeStaysInterface) {
    BuildRequest spec = makeSpec();
    spec.outputFile.clear();
    const BuildInputs inputs = makeInputs();
    const std::string cm = composeCmakeExport("fb24", spec, inputs);
    EXPECT_NE(cm.find("add_library(fb24 INTERFACE)"), std::string::npos);
    EXPECT_EQ(cm.find("IMPORTED_LOCATION"), std::string::npos);
}

TEST(ManifestExportTest, SharedArchiveCmakeIsSharedImported) {
    BuildRequest spec = makeSpec();
    spec.outputFile = std::filesystem::temp_directory_path() / "trust_manifest_test" / "libb.so";
    const BuildInputs inputs = makeInputs();
    const std::string cm = composeCmakeExport("fb24", spec, inputs);
    EXPECT_NE(cm.find("add_library(fb24 SHARED IMPORTED)"), std::string::npos);
    EXPECT_NE(cm.find("libb.so"), std::string::npos);
    EXPECT_EQ(cm.find("STATIC IMPORTED"), std::string::npos);
}

} // namespace
} // namespace trust::toolchain
